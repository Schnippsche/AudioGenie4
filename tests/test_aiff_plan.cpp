// SPDX-License-Identifier: LGPL-2.1-or-later
// M4 AIFF Task 4: the AIFF planner.  The new file is the plan applied to the original, parsed by the fixture's own parser, and opened again by the reader.
#include "catch2/catch_amalgamated.hpp"

#include "config/values.hpp"
#include "formats/aiff_reader.hpp"
#include "session/edit_set.hpp"
#include "support/aiff_write_checks.hpp"
#include "tags/fields.hpp"
#include "write/aiff_plan.hpp"
#include "write/verify_plan.hpp"

#include <algorithm>
#include <tuple>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>

using namespace ag4;
using namespace aiffwrite;
using writecheck::all_copies;
using writecheck::slice;
using writecheck::status_of;
namespace ib = writecheck::ib;

namespace {

const std::string kMueller = "M\xC3\xBCller";

Bytes b(const std::string& s) {
    Bytes out;
    for (char c : s) out.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    return out;
}
Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const Bytes& p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}

rb::Chunk comm() { return rb::comm(2, 100, 16, 44100); }
rb::Chunk ssnd() { return rb::ssnd(rb::pcm_payload(100, 2, 16, true, true)); }
rb::Chunk junk(size_t n) { return rb::Chunk{"JUNK", Bytes(n), {}}; }
rb::Chunk blank(size_t n) { return rb::Chunk{"    ", Bytes(n), {}}; }
rb::Chunk name(const std::string& v) { return rb::text("NAME", v); }
rb::Chunk auth(const std::string& v) { return rb::text("AUTH", v); }
rb::Chunk anno(const std::string& v) { return rb::text("ANNO", v); }
Bytes aiff(std::vector<rb::Chunk> c, rb::Form form = rb::Form::Aiff) { return rb::file(form, c); }

// An ID3v2.3 tag with TIT2 "Old" and `padding` zero bytes behind it.
Bytes id3_tag(size_t padding) {
    Bytes data = ib::b({0});
    ib::put(data, ib::text("Old"));
    return ib::tag_bytes(3, 0, ib::frame("TIT2", data, 0, 3), padding);
}

EditSet set(Field f, const std::string& v) {
    EditSet e;
    e.set(f, v);
    return e;
}
EditSet removal(Field f) {
    EditSet e;
    e.remove(f);
    return e;
}

// Where the form starts: behind the ID3v2 tag at the start of the file (its synchsafe size read by hand), else at 0.
uint64_t form_start(const Bytes& file) {
    if (file.size() < 10 || file[0] != std::byte{'I'}) return 0;
    uint64_t n = 0;
    for (size_t i = 6; i < 10; ++i) n = (n << 7) | static_cast<uint64_t>(file[i]);
    return 10 + n;
}

struct Result {
    WritePlan plan;
    Bytes file;
    Form form;
};

// The plan applied to the original.  Every plan keeps the sound data: their payload is compared here when the original has an SSND chunk, so that no test can forget it.
Result plan_for(const Aiff& w, const EditSet& e, const ConfigValues& c = ConfigValues(), uint64_t form_at = 0) {
    const MemorySource src = w.source();
    Result r;
    r.plan = plan_aiff_save(w.model(), src, e, c);
    r.file = apply_plan(r.plan, w.bytes());
    r.form = parse_form(r.file, form_at);
    const Form old = parse_form(w.bytes(), form_start(w.bytes()));
    if (const ParsedChunk* before = find(old, "SSND")) {
        const ParsedChunk* after = find(r.form, "SSND");
        REQUIRE(after);
        CHECK(payload(r.file, *after) == payload(w.bytes(), *before));
    }
    return r;
}

ConfigValues with_int(int32_t option, int64_t v) {
    ConfigValues c;
    c.assign_int(option, v);
    c.validate();
    return c;
}
ConfigValues keep_all() { return with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE); }
ConfigValues drop_secondaries() { return with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE); }
ConfigValues in_place_only() { return with_int(AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY); }

void check_verified(const Aiff& w, const WritePlan& plan) {
    AudioRanges audio = w.model().audio_ranges;
    audio.exact = true;
    verify_plan(plan, w.model(), audio, Limits());
}

ag4_status plan_status(const Bytes& file, const EditSet& e, const ConfigValues& c = ConfigValues(), std::string* message = nullptr) {
    Aiff w(file);
    const MemorySource src = w.source();
    return status_of([&] { plan_aiff_save(w.model(), src, e, c); }, message);
}

Bytes ssnd_of(const Bytes& file) {
    const Form f = parse_form(file, form_start(file));
    const ParsedChunk* c = find(f, "SSND");
    REQUIRE(c);
    return payload(file, *c);
}

Bytes form_bytes(const Bytes& file, uint64_t begin) {
    const Form f = parse_form(file, begin);
    return slice(file, begin, 8 + f.size);
}

// The first chunk of that ID; a failed check instead of a null pointer when the form has none.
const ParsedChunk& must_find(const Form& form, const std::string& id) {
    const ParsedChunk* c = find(form, id);
    REQUIRE(c);
    return *c;
}

// The text of the first chunk of that ID in the new file.
std::string chunk_text(const Result& r, const std::string& id) {
    const ParsedChunk* c = find(r.form, id);
    REQUIRE(c);
    return as_text(payload(r.file, *c));
}

// The first comment of the first COMT in the new file, read by the fixture's parser.
ParsedComment first_comment(const Result& r) {
    const std::vector<ParsedComment> c = comments_of(payload(r.file, must_find(r.form, "COMT")));
    REQUIRE_FALSE(c.empty());
    return c[0];
}

// The value of a general field of the file, as the reader gives it.
std::string field_of(const Bytes& file, Field f) {
    Aiff back(file);
    const std::vector<std::string> v = field_values(back.model(), f);
    return v.empty() ? std::string("<none>") : v[0];
}

std::string field_of(const TagInstance* t, Field f) {
    REQUIRE(t);
    const std::vector<std::string> v = field_values(*t, f);
    return v.empty() ? std::string("<none>") : v[0];
}

std::string text_of(const TagInstance* t, const std::string& key) {
    if (!t) return "<none>";
    for (const Item& i : t->items)
        if (i.key == key && !i.texts.empty()) return i.texts[0];
    return "<none>";
}

bool has_warning(const WritePlan& p, const std::string& needle) {
    return std::any_of(p.warnings.begin(), p.warnings.end(), [&](const std::string& s) { return s.find(needle) != std::string::npos; });
}
bool has_info(const WritePlan& p, const std::string& needle) {
    return std::any_of(p.infos.begin(), p.infos.end(), [&](const std::string& s) { return s.find(needle) != std::string::npos; });
}

const TagInstance* front_of(const Aiff& w) {
    for (const TagInstance& t : w.model().tags)
        if ((t.type == TagType::Id3v2_3 || t.type == TagType::Id3v2_4 || t.type == TagType::Id3v2_2) && t.position == TagPosition::Start) return &t;
    return nullptr;
}

// The zero bytes between the last item of an ID3v2 tag and its end.
uint64_t padding_of(const TagInstance* t) {
    uint64_t used = t->range.offset + 10;
    for (const Item& i : t->items) used = std::max<uint64_t>(used, i.raw.end());
    return t->range.end() - used;
}

// The file with the pad byte of its last chunk cut and the FORM size set by hand to the new length.
Bytes without_last_pad(Bytes f) {
    REQUIRE(f.back() == std::byte{0});
    f.pop_back();
    const uint64_t size = f.size() - 8;
    for (size_t i = 0; i < 4; ++i) f[4 + i] = static_cast<std::byte>((size >> (8 * (3 - i))) & 0xFF);
    return f;
}

Bytes filled(size_t n, unsigned seed) {
    Bytes out(n);
    for (size_t i = 0; i < n; ++i) out[i] = static_cast<std::byte>((i * 13 + seed) & 0xFF);
    return out;
}

std::string v1_title(const Bytes& file) {
    std::string s;
    for (uint64_t i = 0; i < 30; ++i) {
        const char c = static_cast<char>(file[static_cast<size_t>(file.size() - 128 + 3 + i)]);
        if (c == 0) break;
        s.push_back(c);
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

Bytes lyrics3v2() {
    const std::string fields = "IND0000200";
    char size[8];
    std::snprintf(size, sizeof size, "%06d", static_cast<int>(11 + fields.size()));
    return b("LYRICSBEGIN" + fields + size + "LYRICS200");
}

}  // namespace

// ---- in place and rebuild

TEST_CASE("aiff plan: a title that fits the run and the JUNK behind it goes in place; the rest stays a JUNK", "[aiffplan]") {
    Aiff w(aiff({comm(), name("Old"), junk(100), ssnd()}));
    const Result r = plan_for(w, set(Field::Title, "A longer title"));
    CHECK(r.plan.mode == PlanMode::InPlace);
    CHECK(r.plan.patches.empty());
    CHECK(r.file.size() == w.bytes().size());
    REQUIRE(ids(r.form) == "COMM|NAME|JUNK|SSND");
    CHECK(chunk_text(r, "NAME") == "A longer title");
    // the window: NAME 8 + 4, JUNK 8 + 100; the new NAME 8 + 14: a rest of 98, a JUNK with 90 bytes
    CHECK(must_find(r.form, "JUNK").size == 90);
    CHECK(field_of(r.file, Field::Title) == "A longer title");
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: the filler counts as room and becomes a JUNK (A9)", "[aiffplan]") {
    Aiff w(aiff({comm(), name("Old"), blank(100), ssnd()}));
    const Result r = plan_for(w, set(Field::Title, "A longer title"));
    CHECK(r.plan.mode == PlanMode::InPlace);
    CHECK(r.file.size() == w.bytes().size());
    REQUIRE(ids(r.form) == "COMM|NAME|JUNK|SSND");
    CHECK(must_find(r.form, "JUNK").size == 90);
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: a run that outgrows its room is a rebuild with a JUNK of PaddingRiff and the FORM size patched", "[aiffplan]") {
    Aiff w(aiff({comm(), name("Old"), ssnd()}));
    const Result r = plan_for(w, set(Field::Comment, std::string(3000, 'c')), with_int(AG4_OPT_PADDING_RIFF, 600));
    CHECK(r.plan.mode == PlanMode::Rebuild);
    REQUIRE(r.plan.patches.size() == 1);
    CHECK(r.form.size == r.file.size() - 8);
    REQUIRE(ids(r.form) == "COMM|NAME|ANNO|JUNK|SSND");
    CHECK(must_find(r.form, "JUNK").size == 600);
    CHECK(chunk_text(r, "ANNO") == std::string(3000, 'c'));
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: PaddingRiff 0 leaves no JUNK", "[aiffplan]") {
    Aiff w(aiff({comm(), name("Old"), ssnd()}));
    const Result r = plan_for(w, set(Field::Comment, std::string(3000, 'c')), with_int(AG4_OPT_PADDING_RIFF, 0));
    CHECK(r.plan.mode == PlanMode::Rebuild);
    CHECK(r.form.size == r.file.size() - 8);
    REQUIRE(ids(r.form) == "COMM|NAME|ANNO|SSND");
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: a rest of 1 to 7 bytes and a rest above MaxPadding are a rebuild", "[aiffplan]") {
    // NAME "Old title!" has 8 + 10 bytes: the same room is in place, a rest of 2 and of 6 bytes cannot be a JUNK
    Aiff w(aiff({comm(), name("Old title!"), ssnd()}));
    const Result same = plan_for(w, set(Field::Title, "Old titl?!"));
    CHECK(same.plan.mode == PlanMode::InPlace);
    check_verified(w, same.plan);
    const Result odd_value = plan_for(w, set(Field::Title, "Old titl?"));   // 9 + a pad byte: the same room
    CHECK(odd_value.plan.mode == PlanMode::InPlace);
    check_verified(w, odd_value.plan);
    for (const char* shorter : {"Old titl", "Old"}) {
        const Result r = plan_for(w, set(Field::Title, shorter));
        CHECK(r.plan.mode == PlanMode::Rebuild);
        CHECK(r.form.size == r.file.size() - 8);
        CHECK(chunk_text(r, "NAME") == shorter);
        CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
        check_verified(w, r.plan);
    }
    // a rest of exactly 8 bytes is an empty JUNK
    const Result eight = plan_for(w, set(Field::Title, "Ol"));
    CHECK(eight.plan.mode == PlanMode::InPlace);
    REQUIRE(find(eight.form, "JUNK"));
    CHECK(must_find(eight.form, "JUNK").size == 0);
    check_verified(w, eight.plan);

    Aiff big(aiff({comm(), name("Old"), junk(5000), ssnd()}));
    ConfigValues c;
    for (const int32_t id : {AG4_OPT_PADDING_ID3V2, AG4_OPT_PADDING_MP4, AG4_OPT_PADDING_FLAC, AG4_OPT_PADDING_ASF, AG4_OPT_PADDING_OPUS_TAGS, AG4_OPT_PADDING_RIFF}) c.assign_int(id, 100);
    c.assign_int(AG4_OPT_MAX_PADDING, 1000);
    c.validate();
    const Result above = plan_for(big, set(Field::Title, "New"), c);
    CHECK(above.plan.mode == PlanMode::Rebuild);
    CHECK(must_find(above.form, "JUNK").size == 100);
    check_verified(big, above.plan);
}

TEST_CASE("aiff plan: an odd window is a rebuild, and the pad byte the last chunk lacked is written", "[aiffplan]") {
    // SSND, then NAME "Odd" as the last chunk without its pad byte: the window has 11 bytes
    Aiff w(without_last_pad(aiff({comm(), ssnd(), name("Odd")})));
    const Result r = plan_for(w, set(Field::Title, "A"));
    CHECK(r.plan.mode == PlanMode::Rebuild);
    CHECK(r.form.size == r.file.size() - 8);
    CHECK(chunk_text(r, "NAME") == "A");
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
    // an unchanged last chunk of a rewritten run keeps its bytes and gets its pad byte, counted in the form
    Aiff run(without_last_pad(aiff({comm(), ssnd(), auth("Art"), name("Odd")})));
    const Result s = plan_for(run, set(Field::Artist, "Other artist"), with_int(AG4_OPT_PADDING_RIFF, 0));
    REQUIRE(ids(s.form) == "COMM|SSND|AUTH|NAME");
    CHECK(s.form.chunks[3].padded);
    CHECK(s.form.size == s.file.size() - 8);
    CHECK(chunk_text(s, "NAME") == "Odd");
    check_verified(run, s.plan);
}

TEST_CASE("aiff plan: an odd value is padded outside its size", "[aiffplan]") {
    Aiff w(aiff({comm(), ssnd()}));
    const Result r = plan_for(w, set(Field::Title, "Odd"));
    const ParsedChunk* c = find(r.form, "NAME");
    REQUIRE(c);
    CHECK(c->size == 3);
    CHECK(c->padded);
    CHECK(as_text(payload(r.file, *c)) == "Odd");
    CHECK(r.file[static_cast<size_t>(c->offset + 8 + 3)] == std::byte{0});
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: AIFF-C - the form type and FVER stay", "[aiffplan]") {
    Aiff w(aiff({rb::fver(), rb::comm_c(2, 100, 16, 44100, "NONE", "none"), ssnd()}, rb::Form::Aifc));
    const Result r = plan_for(w, set(Field::Title, "New"));
    const Form old = parse_form(w.bytes());
    CHECK(r.form.type == "AIFC");
    REQUIRE(ids(r.form) == "FVER|COMM|NAME|JUNK|SSND");
    CHECK(r.form.size == r.file.size() - 8);
    for (const char* id : {"FVER", "COMM"}) {
        const ParsedChunk* before = find(old, id);
        const ParsedChunk* after = find(r.form, id);
        REQUIRE(after);
        CHECK(payload(r.file, *after) == payload(w.bytes(), *before));
        CHECK(after->offset == before->offset);
    }
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: InPlaceOnly refuses what does not fit; AlwaysRebuild lays out as a rebuild", "[aiffplan]") {
    Aiff w(aiff({comm(), name("Old"), junk(100), ssnd()}));
    std::string message;
    CHECK(plan_status(w.bytes(), set(Field::Comment, std::string(3000, 'c')), in_place_only(), &message) == AG4_UNSUPPORTED);
    CHECK(message.find("cannot be written in place") != std::string::npos);
    const Result fits = plan_for(w, set(Field::Title, "A longer title"), in_place_only());
    CHECK(fits.plan.mode == PlanMode::InPlace);
    check_verified(w, fits.plan);

    // a new chunk, a removal and a further chunk under InPlaceOnly: refused with their reasons
    CHECK(plan_status(aiff({comm(), ssnd()}), set(Field::Title, "x"), in_place_only(), &message) == AG4_UNSUPPORTED);
    CHECK(message.find("SSND") != std::string::npos);
    CHECK(plan_status(w.bytes(), removal(Field::Title), in_place_only(), &message) == AG4_UNSUPPORTED);
    CHECK(message.find("run of text chunks") != std::string::npos);
    CHECK(plan_status(aiff({comm(), name("One"), name("Two"), ssnd()}), set(Field::Title, "New"), in_place_only(), &message) == AG4_UNSUPPORTED);
    CHECK(message.find("further text chunk") != std::string::npos);

    const Result forced = plan_for(w, set(Field::Title, "A longer title"), with_int(AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD));
    CHECK(forced.plan.mode == PlanMode::Rebuild);
    CHECK(forced.plan.patches.size() == 1);
    CHECK(forced.form.size == forced.file.size() - 8);
    REQUIRE(ids(forced.form) == "COMM|NAME|JUNK|SSND");
    CHECK(must_find(forced.form, "JUNK").size == 4096);   // the default of PaddingRiff, not the rest of the window
    CHECK(ssnd_of(forced.file) == ssnd_of(w.bytes()));
    check_verified(w, forced.plan);

    const Result none = plan_for(w, EditSet());
    CHECK(all_copies(none.plan));
    CHECK(none.file == w.bytes());
    check_verified(w, none.plan);
}

TEST_CASE("aiff plan: a window that fits keeps its layout in a rebuild", "[aiffplan]") {
    // the first run fits its JUNK, the second run grows: the rest of the first window stays a JUNK of the rest, not of PaddingRiff
    Aiff w(aiff({comm(), name("Old"), junk(100), ssnd(), auth("A")}));
    EditSet e;
    e.set(Field::Title, "A longer title");
    e.set(Field::Artist, std::string(300, 'a'));
    const Result r = plan_for(w, e, with_int(AG4_OPT_PADDING_RIFF, 600));
    CHECK(r.plan.mode == PlanMode::Rebuild);
    REQUIRE(ids(r.form) == "COMM|NAME|JUNK|SSND|AUTH|JUNK");
    CHECK(r.form.chunks[2].size == 90);
    CHECK(r.form.chunks[5].size == 600);
    CHECK(r.form.size == r.file.size() - 8);
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: the same value again changes nothing", "[aiffplan]") {
    Aiff w(aiff({comm(), name("Old"), rb::comt({{7, 3, "note"}}), ssnd()}));
    const Result title = plan_for(w, set(Field::Title, "Old"));
    CHECK(title.plan.mode == PlanMode::InPlace);
    CHECK(all_copies(title.plan));
    CHECK(title.file == w.bytes());
    check_verified(w, title.plan);
    const Result comment = plan_for(w, set(Field::Comment, "note"));
    CHECK(all_copies(comment.plan));
    CHECK(comment.file == w.bytes());
    check_verified(w, comment.plan);
    // the last chunk of the form without its pad byte: nothing changes either
    Aiff last(without_last_pad(aiff({comm(), ssnd(), name("Odd")})));
    const Result unpadded = plan_for(last, set(Field::Title, "Odd"));
    CHECK(unpadded.plan.mode == PlanMode::InPlace);
    CHECK(all_copies(unpadded.plan));
    CHECK(unpadded.file == last.bytes());
    check_verified(last, unpadded.plan);
}

// ---- new chunks (A4, A5, A10)

TEST_CASE("aiff plan: a file without tags gets text chunks directly in front of SSND", "[aiffplan]") {
    Aiff w(aiff({comm(), ssnd()}));
    const Result r = plan_for(w, set(Field::Title, "New"));
    CHECK(r.plan.mode == PlanMode::Rebuild);
    REQUIRE(ids(r.form) == "COMM|NAME|JUNK|SSND");
    CHECK(must_find(r.form, "JUNK").size == 4096);
    CHECK(r.form.size == r.file.size() - 8);
    CHECK(field_of(r.file, Field::Title) == "New");
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: SSND before COMM - the new chunks go in front of SSND", "[aiffplan]") {
    Aiff w(aiff({ssnd(), comm()}));
    const Result r = plan_for(w, set(Field::Title, "New"));
    REQUIRE(ids(r.form) == "NAME|JUNK|SSND|COMM");
    CHECK(r.form.size == r.file.size() - 8);
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: a form without SSND - behind the last chunk, after a pad byte for a last chunk without one", "[aiffplan]") {
    const rb::Chunk comm0 = rb::comm(1, 0, 16, 8000);
    {   // XTRA of 3 bytes is the last chunk and has no pad byte
        Aiff w(without_last_pad(aiff({comm0, rb::Chunk{"XTRA", b("abc"), {}}})));
        REQUIRE(parse_form(w.bytes()).chunks[1].padded == false);
        const Result r = plan_for(w, set(Field::Title, "New"));
        REQUIRE(ids(r.form) == "COMM|XTRA|NAME|JUNK");
        CHECK(r.form.chunks[1].padded);
        CHECK(as_text(payload(r.file, r.form.chunks[1])) == "abc");
        CHECK(r.file[static_cast<size_t>(r.form.chunks[1].offset + 8 + 3)] == std::byte{0});
        CHECK(r.form.size == r.file.size() - 8);
        CHECK(field_of(r.file, Field::Title) == "New");
        check_verified(w, r.plan);
    }
    {   // a last chunk with its pad byte gets no second one
        Aiff w(aiff({comm0, rb::Chunk{"XTRA", b("abc"), {}}}));
        const Result r = plan_for(w, set(Field::Title, "New"));
        REQUIRE(ids(r.form) == "COMM|XTRA|NAME|JUNK");
        CHECK(r.form.chunks[2].offset == r.form.chunks[1].offset + 12);
        CHECK(r.form.size == r.file.size() - 8);
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: a last chunk without a pad byte that a window rewrites or removes gets no second pad byte in front of a new chunk", "[aiffplan]") {
    const rb::Chunk comm0 = rb::comm(1, 0, 16, 8000);
    Aiff w(without_last_pad(aiff({comm0, name("Odd")})));
    {   // the run is rewritten (even) and an ID3 chunk is new: the chunks must follow each other without a stray byte
        EditSet e;
        e.set(Field::Title, "New");
        e.set(Field::Track, "1");
        const Result r = plan_for(w, e);
        REQUIRE(ids(r.form) == "COMM|NAME|JUNK|ID3 ");
        CHECK(r.form.size == r.file.size() - 8);
        CHECK(field_of(r.file, Field::Track) == "1");
        check_verified(w, r.plan);
    }
    {   // the run is removed by the policy: the new ID3 chunk follows COMM directly
        const Result r = plan_for(w, set(Field::Track, "1"), drop_secondaries());
        REQUIRE(ids(r.form) == "COMM|ID3 ");
        CHECK(r.form.size == r.file.size() - 8);
        CHECK(field_of(r.file, Field::Title) == "Odd");   // R2
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: a field the text lacks creates a new ID3 chunk next to new text chunks", "[aiffplan]") {
    Aiff w(aiff({comm(), ssnd()}));
    EditSet e;
    e.set(Field::Title, "T");
    e.set(Field::Album, "L");
    const Result r = plan_for(w, e);
    REQUIRE(ids(r.form) == "COMM|NAME|JUNK|ID3 |SSND");
    CHECK(chunk_text(r, "NAME") == "T");
    CHECK(r.form.size == r.file.size() - 8);
    Aiff back(r.file);
    CHECK(text_of(back.id3_tag(), "TIT2") == "T");
    CHECK(text_of(back.id3_tag(), "TALB") == "L");
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
    // a run that is rewritten directly in front of the place of the new chunk
    Aiff with_text(aiff({comm(), name("Old"), ssnd()}));
    const Result s = plan_for(with_text, e);
    REQUIRE(ids(s.form) == "COMM|NAME|JUNK|ID3 |SSND");   // "T" leaves a rest of 2 bytes in the window of "Old": the rebuild's JUNK
    CHECK(chunk_text(s, "NAME") == "T");
    CHECK(s.form.size == s.file.size() - 8);
    check_verified(with_text, s.plan);
}

TEST_CASE("aiff plan: a value beyond ASCII goes into a new ID3 chunk, which takes the text values too (A5, P1)", "[aiffplan]") {
    Aiff w(aiff({comm(), name("Old"), auth("Art"), ssnd()}));
    const Result r = plan_for(w, set(Field::Title, kMueller));
    REQUIRE(ids(r.form) == "COMM|NAME|AUTH|ID3 |SSND");
    CHECK(field_of(r.file, Field::Title) == kMueller);
    Aiff back(r.file);
    CHECK(text_of(back.id3_tag(), "TIT2") == kMueller);
    CHECK(text_of(back.id3_tag(), "TPE1") == "Art");
    CHECK(has_warning(r.plan, "Title"));
    CHECK(chunk_text(r, "NAME") == "Old");
    CHECK(chunk_text(r, "AUTH") == "Art");
    CHECK(r.form.size == r.file.size() - 8);
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: a value beyond ASCII in a file without tags is in the new ID3 chunk alone", "[aiffplan]") {
    Aiff w(aiff({comm(), ssnd()}));
    const Result r = plan_for(w, set(Field::Title, kMueller));
    REQUIRE(ids(r.form) == "COMM|ID3 |SSND");
    CHECK(field_of(r.file, Field::Title) == kMueller);
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: removing from a file without tags writes nothing, with an info", "[aiffplan]") {
    Aiff w(aiff({comm(), ssnd()}));
    const Result r = plan_for(w, removal(Field::Title));
    CHECK(all_copies(r.plan));
    CHECK(r.file == w.bytes());
    CHECK(has_info(r.plan, "nothing to remove"));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: a removal of a field the text lacks, text primary: an info", "[aiffplan]") {
    Aiff w(aiff({comm(), name("T"), ssnd()}));
    const Result r = plan_for(w, removal(Field::Album));
    CHECK(all_copies(r.plan));
    CHECK(r.file == w.bytes());
    CHECK(has_info(r.plan, "nothing to remove"));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: Rating and ReplayGain have no text chunk and go into the ID3 chunk", "[aiffplan][rating]") {
    for (const Bytes& form : {aiff({comm(), name("T"), ssnd()}), aiff({comm(), ssnd()}), aiff({comm(), ssnd(), rb::id3(id3_tag(100), true)})})
        for (const auto& [f, value] : {std::pair<Field, const char*>{Field::Rating, "3"}, {Field::ReplayGainTrack, "-3.5 dB"}, {Field::ReplayGainAlbum, "-3.5 dB"}}) {
            Aiff w(form);
            const Result r = plan_for(w, set(f, value));
            CHECK(field_of(r.file, f) == value);
            check_verified(w, r.plan);
        }
    CHECK(plan_status(aiff({comm(), ssnd()}), set(Field::Rating, "256")) == AG4_VALUE_NOT_REPRESENTABLE);
}

// ---- the text rules

TEST_CASE("aiff plan: the first comment of COMT changes, its time stamp and marker stay; ANNO stays (A6)", "[aiffplan]") {
    Aiff w(aiff({comm(), rb::comt({{7, 3, "old"}, {8, 0, "second"}}), anno("a"), ssnd()}));
    const Result r = plan_for(w, set(Field::Comment, "new"));
    CHECK(field_of(r.file, Field::Comment) == "new");
    const std::vector<ParsedComment> c = comments_of(payload(r.file, must_find(r.form, "COMT")));
    REQUIRE(c.size() == 2);
    CHECK(c[0].time_stamp == 7);
    CHECK(c[0].marker == 3);
    CHECK(c[0].text == "new");
    CHECK(c[1].time_stamp == 8);
    CHECK(c[1].marker == 0);
    CHECK(c[1].text == "second");
    CHECK(chunk_text(r, "ANNO") == "a");
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
    Aiff back(r.file);
    REQUIRE(back.text_tag());
    REQUIRE(back.text_tag()->items.size() == 3);
    CHECK(back.text_tag()->items[0].numbers[0] == 7);
    CHECK(back.text_tag()->items[0].numbers[1] == 3);
}

TEST_CASE("aiff plan: a Comment goes into the first ANNO without COMT; further ANNO stay (A6, A8)", "[aiffplan]") {
    Aiff w(aiff({comm(), anno("a"), anno("b"), ssnd()}));
    const Result r = plan_for(w, set(Field::Comment, "new"));
    REQUIRE(ids(r.form) == "COMM|ANNO|ANNO|JUNK|SSND");
    CHECK(as_text(payload(r.file, r.form.chunks[1])) == "new");
    CHECK(as_text(payload(r.file, r.form.chunks[2])) == "b");
    CHECK(field_of(r.file, Field::Comment) == "new");
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: a new Comment is an ANNO (A6)", "[aiffplan]") {
    Aiff w(aiff({comm(), name("T"), ssnd()}));
    const Result r = plan_for(w, set(Field::Comment, "new"));
    REQUIRE(ids(r.form) == "COMM|NAME|ANNO|JUNK|SSND");
    CHECK(chunk_text(r, "ANNO") == "new");
    CHECK(find(r.form, "COMT") == nullptr);
    CHECK(field_of(r.file, Field::Comment) == "new");
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: a COMT without comments does not take the Comment", "[aiffplan]") {
    Aiff w(aiff({comm(), rb::comt({}), ssnd()}));
    const Result r = plan_for(w, set(Field::Comment, "new"));
    REQUIRE(ids(r.form) == "COMM|COMT|ANNO|JUNK|SSND");
    CHECK(comments_of(payload(r.file, must_find(r.form, "COMT"))).empty());
    CHECK(chunk_text(r, "ANNO") == "new");
    CHECK(field_of(r.file, Field::Comment) == "new");
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: a Comment above 65,535 bytes for a COMT target goes into a new ID3 chunk", "[aiffplan]") {
    Aiff w(aiff({comm(), rb::comt({{7, 3, "old"}}), ssnd()}));
    const std::string longest(65535, 'c'), above(65536, 'c');
    {   // exactly 65,535 bytes fit the comment
        const Result r = plan_for(w, set(Field::Comment, longest));
        CHECK(find(r.form, "ID3 ") == nullptr);
        CHECK(first_comment(r).text == longest);
        check_verified(w, r.plan);
    }
    {
        const Result r = plan_for(w, set(Field::Comment, above));
        REQUIRE(ids(r.form) == "COMM|COMT|ID3 |SSND");
        CHECK(first_comment(r).text == "old");
        CHECK(has_warning(r.plan, "Comment"));
        CHECK(field_of(r.file, Field::Comment) == above);
        CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
        check_verified(w, r.plan);
    }
    {   // an ANNO has no such limit
        Aiff a(aiff({comm(), anno("a"), ssnd()}));
        const Result r = plan_for(a, set(Field::Comment, above));
        CHECK(find(r.form, "ID3 ") == nullptr);
        CHECK(chunk_text(r, "ANNO") == above);
        check_verified(a, r.plan);
    }
}

namespace {

// A second identical save changes nothing: what the first one wrote reads back as the planner assumed.
void check_second_save_changes_nothing(const Result& r, const EditSet& e) {
    Aiff back(r.file);
    const Result again = plan_for(back, e);
    CHECK(all_copies(again.plan));
    CHECK(again.file == r.file);
    check_verified(back, again.plan);
}

}  // namespace

TEST_CASE("aiff plan: the target of the Comment is the first COMT with a comment in any run, else the first ANNO (C1)", "[aiffplan]") {
    Aiff w(aiff({comm(), anno("a"), ssnd(), rb::comt({{7, 0, "c"}})}));
    REQUIRE(field_of(w.bytes(), Field::Comment) == "c");
    const EditSet e = set(Field::Comment, "new");
    const Result r = plan_for(w, e);
    CHECK(first_comment(r).text == "new");
    CHECK(first_comment(r).time_stamp == 7);
    CHECK(chunk_text(r, "ANNO") == "a");
    CHECK(field_of(r.file, Field::Comment) == "new");
    check_verified(w, r.plan);
    check_second_save_changes_nothing(r, e);
    // within a run too, in whatever order the chunks stand
    Aiff run(aiff({comm(), anno("a"), rb::comt({{7, 0, "c"}}), ssnd()}));
    const Result s = plan_for(run, e);
    CHECK(chunk_text(s, "ANNO") == "a");
    CHECK(first_comment(s).text == "new");
    CHECK(field_of(s.file, Field::Comment) == "new");
    check_verified(run, s.plan);
    check_second_save_changes_nothing(s, e);
    // a COMT without comments holds no target: the ANNO of a later run does
    Aiff later(aiff({comm(), rb::comt({}), ssnd(), anno("a")}));
    const Result t = plan_for(later, e);
    CHECK(chunk_text(t, "ANNO") == "new");
    CHECK(field_of(t.file, Field::Comment) == "new");
    check_verified(later, t.plan);
    check_second_save_changes_nothing(t, e);
    // the limit of a comment counts for the COMT of a later run: the ANNO in front of it does not take the value
    Aiff limit(aiff({comm(), anno("a"), ssnd(), rb::comt({{7, 0, "c"}})}));
    const std::string above(65536, 'c');
    const Result u = plan_for(limit, set(Field::Comment, above));
    REQUIRE(ids(u.form) == "COMM|ANNO|ID3 |SSND|COMT");
    CHECK(chunk_text(u, "ANNO") == "a");
    CHECK(first_comment(u).text == "c");
    CHECK(field_of(u.file, Field::Comment) == above);
    check_verified(limit, u.plan);
}

TEST_CASE("aiff plan: an empty ANNO holds no Comment: the first non-empty ANNO is the target and the empty one stays (C1)", "[aiffplan]") {
    const Bytes original = aiff({comm(), anno(""), anno("b"), junk(100), ssnd()});
    Aiff w(original);
    REQUIRE(field_of(original, Field::Comment) == "b");
    const EditSet e = set(Field::Comment, "x");
    const Result r = plan_for(w, e);
    CHECK(r.plan.mode == PlanMode::InPlace);
    REQUIRE(ids(r.form) == "COMM|ANNO|ANNO|JUNK|SSND");
    CHECK(r.form.chunks[1].size == 0);
    CHECK(as_text(payload(r.file, r.form.chunks[2])) == "x");
    CHECK(field_of(r.file, Field::Comment) == "x");
    check_verified(w, r.plan);
    check_second_save_changes_nothing(r, e);
    {   // the value it already reads changes nothing
        const Result same = plan_for(w, set(Field::Comment, "b"));
        CHECK(all_copies(same.plan));
        CHECK(same.file == original);
        check_verified(w, same.plan);
    }
    {   // a NUL as its first byte makes an ANNO read empty too (A2); it stays as stored
        const std::string hidden("\0hidden", 7);
        Aiff nul(aiff({comm(), anno(hidden), anno("b"), ssnd()}));
        REQUIRE(field_of(nul.bytes(), Field::Comment) == "b");
        const Result s = plan_for(nul, e);
        REQUIRE(ids(s.form) == "COMM|ANNO|ANNO|SSND");
        CHECK(as_text(payload(s.file, s.form.chunks[1])) == hidden);
        CHECK(as_text(payload(s.file, s.form.chunks[2])) == "x");
        CHECK(field_of(s.file, Field::Comment) == "x");
        check_verified(nul, s.plan);
    }
    {   // a value the text cannot hold (A5) goes into a new ID3 chunk and both ANNO stay
        const Result s = plan_for(w, set(Field::Comment, kMueller));
        REQUIRE(ids(s.form) == "COMM|ANNO|ANNO|JUNK|ID3 |SSND");
        CHECK(s.form.chunks[1].size == 0);
        CHECK(as_text(payload(s.file, s.form.chunks[2])) == "b");
        CHECK(field_of(s.file, Field::Comment) == kMueller);
        check_verified(w, s.plan);
    }
    {   // SyncExisting next to an ID3 chunk takes the same target
        Aiff sync(aiff({comm(), anno(""), anno("b"), junk(100), ssnd(), rb::id3(id3_tag(100), true)}));
        const Result s = plan_for(sync, e);
        REQUIRE(ids(s.form) == "COMM|ANNO|ANNO|JUNK|SSND|ID3 ");
        CHECK(s.form.chunks[1].size == 0);
        CHECK(as_text(payload(s.file, s.form.chunks[2])) == "x");
        CHECK(field_of(s.file, Field::Comment) == "x");
        check_verified(sync, s.plan);
    }
}

TEST_CASE("aiff plan: an empty ANNO alone holds no target: a new ANNO is appended and the empty one stays (C1, A6)", "[aiffplan]") {
    Aiff w(aiff({comm(), anno(""), ssnd()}));
    REQUIRE(field_of(w.bytes(), Field::Comment) == "<none>");
    const EditSet e = set(Field::Comment, "x");
    const Result r = plan_for(w, e);
    CHECK(r.plan.mode == PlanMode::Rebuild);
    REQUIRE(ids(r.form) == "COMM|ANNO|ANNO|JUNK|SSND");
    CHECK(r.form.size == r.file.size() - 8);
    CHECK(r.form.chunks[1].size == 0);
    CHECK(as_text(payload(r.file, r.form.chunks[2])) == "x");
    CHECK(field_of(r.file, Field::Comment) == "x");
    check_verified(w, r.plan);
    check_second_save_changes_nothing(r, e);
    // P1: an empty ANNO gives the new ID3 chunk no Comment
    const Result album = plan_for(w, set(Field::Album, "L"));
    Aiff back(album.file);
    CHECK(field_of(back.id3_tag(), Field::Comment) == "<none>");
    CHECK(field_of(album.file, Field::Comment) == "<none>");
    check_verified(w, album.plan);
}

TEST_CASE("aiff plan: a run above MaxTagSize + 4096 that would be rewritten is refused before it is read", "[aiffplan]") {
    const ConfigValues small = with_int(AG4_OPT_MAX_TAG_SIZE, 1024);
    const rb::Chunk block = anno(std::string(1016, '\0'));   // 1024 bytes with its header; the reader cuts it to nothing and keeps nothing of it (A2)
    std::string message;
    // exactly 1024 + 4096
    CHECK(plan_status(aiff({comm(), block, block, block, block, block, ssnd()}), set(Field::Title, "x"), small) == AG4_OK);
    // above it, by one more chunk of two bytes
    CHECK(plan_status(aiff({comm(), block, block, block, block, block, anno("ab"), ssnd()}), set(Field::Title, "x"), small, &message) == AG4_LIMIT_EXCEEDED);
    CHECK(message.find("MaxTagSize") != std::string::npos);
    // a run that the edits do not touch is not read and not limited
    CHECK(plan_status(aiff({comm(), name("Old"), rb::Chunk{"APPL", b("ab"), {}}, block, block, block, block, block, anno("ab"), ssnd()}), set(Field::Title, "x"), small) == AG4_OK);
    // without the option, the same file saves
    CHECK(plan_status(aiff({comm(), block, block, block, block, block, anno("ab"), ssnd()}), set(Field::Title, "x")) == AG4_OK);
}

namespace {

const std::vector<Field> kAllFields = {Field::Title, Field::Artist, Field::Album, Field::AlbumArtist, Field::Composer, Field::Genre, Field::Year, Field::Date, Field::Track, Field::TrackTotal, Field::Disc,
                                       Field::DiscTotal, Field::Comment, Field::Lyrics, Field::Copyright, Field::Encoder, Field::Bpm, Field::Isrc, Field::Compilation};

// An ID3v2.3 tag of these text frames with 400 bytes of padding.
Bytes frames_tag(std::initializer_list<std::pair<std::string, std::string>> frames, size_t padding = 400) {
    Bytes body;
    for (const auto& [frame, text] : frames) {
        Bytes data = ib::b({0});
        ib::put(data, ib::text(text));
        ib::put(body, ib::frame(frame, data, 0, 3));
    }
    return ib::tag_bytes(3, 0, body, padding);
}

// An ID3v1 tag that holds the Title alone (no track, genre 255).
Bytes v1_with_title(const std::string& title) {
    Bytes v1 = writecheck::id3v1_tag(title, "", 0, 255);
    std::fill(v1.begin() + 63, v1.begin() + 125, std::byte{0});
    return v1;
}

// E1: every field the edits do not name reads the same before and after.
void check_unedited_read_the_same(const Bytes& before, const Bytes& after, const EditSet& e) {
    Aiff a(before), z(after);
    for (const Field f : kAllFields) {
        if (e.find(f)) continue;
        INFO("field " << static_cast<int>(f));
        CHECK(field_values(z.model(), f) == field_values(a.model(), f));
    }
}

}  // namespace

TEST_CASE("aiff plan: Remove - a field only a dropped ID3 chunk holds moves into the front tag and reads the same (E1)", "[aiffplan][front]") {
    const Bytes tag = frames_tag({{"TPE1", "front artist"}});
    Aiff w(cat({tag, aiff({comm(), name("name title"), rb::id3(frames_tag({{"TIT2", "chunk title"}, {"TCOM", "chunk composer"}}), true), ssnd()})}));
    REQUIRE(field_of(w.bytes(), Field::Title) == "chunk title");
    const EditSet e = set(Field::Album, "L");
    const Result r = plan_for(w, e, drop_secondaries(), tag.size());
    CHECK(ids(r.form) == "COMM|SSND");
    CHECK(field_of(r.file, Field::Title) == "chunk title");
    Aiff back(r.file);
    CHECK(field_of(front_of(back), Field::Title) == "chunk title");
    CHECK(field_of(front_of(back), Field::Composer) == "chunk composer");
    check_unedited_read_the_same(w.bytes(), r.file, e);
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: Remove - a field only the ID3v1 tag holds moves into the primary, whichever it is (E1)", "[aiffplan][front]") {
    const Bytes v1 = v1_with_title("v1 title");
    const EditSet e = set(Field::Album, "L");
    {   // an ID3 chunk
        Aiff w(cat({aiff({comm(), rb::id3(frames_tag({{"TPE1", "a"}}), true), ssnd()}), v1}));
        REQUIRE(field_of(w.bytes(), Field::Title) == "v1 title");
        const Result r = plan_for(w, e, drop_secondaries());
        CHECK(r.file.size() == parse_form(r.file).size + 8);   // the ID3v1 tag is gone
        Aiff back(r.file);
        CHECK(field_of(back.id3_tag(), Field::Title) == "v1 title");
        check_unedited_read_the_same(w.bytes(), r.file, e);
        check_verified(w, r.plan);
    }
    {   // a front tag
        const Bytes tag = frames_tag({{"TPE1", "a"}});
        Aiff w(cat({tag, aiff({comm(), ssnd()}), v1}));
        const Result r = plan_for(w, e, drop_secondaries(), tag.size());
        Aiff back(r.file);
        CHECK(field_of(front_of(back), Field::Title) == "v1 title");
        check_unedited_read_the_same(w.bytes(), r.file, e);
        check_verified(w, r.plan);
    }
    {   // the text: it takes what it can hold, and stays the primary
        Aiff w(cat({aiff({comm(), auth("a"), junk(100), ssnd()}), v1}));
        const EditSet artist = set(Field::Artist, "b");
        const Result r = plan_for(w, artist, drop_secondaries());
        CHECK(ids(r.form) == "COMM|AUTH|NAME|JUNK|SSND");
        CHECK(chunk_text(r, "NAME") == "v1 title");
        check_unedited_read_the_same(w.bytes(), r.file, artist);
        check_verified(w, r.plan);
    }
    {   // the text cannot hold what the ID3v1 tag gives: a new ID3 chunk is the primary and takes the text values too (A5, P1)
        Aiff w(cat({aiff({comm(), name("n"), junk(100), ssnd()}), writecheck::id3v1_tag("", "")}));
        REQUIRE(field_of(w.bytes(), Field::Album) == "Old album");
        const EditSet title = set(Field::Title, "New");
        const Result r = plan_for(w, title, drop_secondaries());
        Aiff back(r.file);
        REQUIRE(back.id3_tag());
        CHECK(field_of(back.id3_tag(), Field::Album) == "Old album");
        CHECK(field_of(back.id3_tag(), Field::Title) == "New");
        check_unedited_read_the_same(w.bytes(), r.file, title);
        check_verified(w, r.plan);
    }
    {   // ... and the text it replaces reads on: the NAME nobody edited is in the new chunk
        Aiff w(cat({aiff({comm(), name("n"), junk(100), ssnd()}), writecheck::id3v1_tag("", "")}));
        const EditSet artist = set(Field::Artist, "b");
        const Result r = plan_for(w, artist, drop_secondaries());
        Aiff back(r.file);
        REQUIRE(back.id3_tag());
        CHECK(field_of(back.id3_tag(), Field::Title) == "n");
        CHECK(back.text_tag() == nullptr);
        check_unedited_read_the_same(w.bytes(), r.file, artist);
        check_verified(w, r.plan);
    }
    {   // ... a byte beyond ASCII too
        const Bytes latin = v1_with_title("M\xFCller");
        Aiff w(cat({aiff({comm(), auth("a"), junk(100), ssnd()}), latin}));
        REQUIRE(field_of(w.bytes(), Field::Title) == kMueller);
        const EditSet artist = set(Field::Artist, "b");
        const Result r = plan_for(w, artist, drop_secondaries());
        Aiff back(r.file);
        REQUIRE(back.id3_tag());
        CHECK(field_of(back.id3_tag(), Field::Title) == kMueller);
        check_unedited_read_the_same(w.bytes(), r.file, artist);
        check_verified(w, r.plan);
    }
    {   // no tag but the ID3v1 tag: a removal of another field does not lose the value it holds
        Aiff w(cat({aiff({comm(), ssnd()}), v1}));
        const EditSet artist = removal(Field::Artist);
        const Result r = plan_for(w, artist, drop_secondaries());
        CHECK(ids(r.form) == "COMM|NAME|JUNK|SSND");
        CHECK(field_of(r.file, Field::Title) == "v1 title");
        check_verified(w, r.plan);
    }
    {   // the removed field itself goes, and nothing comes back
        Aiff w(cat({aiff({comm(), ssnd()}), v1}));
        const Result r = plan_for(w, removal(Field::Title), drop_secondaries());
        CHECK(ids(r.form) == "COMM|SSND");
        CHECK(field_of(r.file, Field::Title) == "<none>");
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: Remove - a field a second ID3 chunk holds reads the same; the chunk stays copied; the text value does not replace it (E1, C4)", "[aiffplan][id3]") {
    const Bytes second = frames_tag({{"TIT2", "id3title"}});
    Aiff w(aiff({comm(), name("nameZ9"), anno("note"), rb::id3(frames_tag({{"TPE1", "id3artist"}}), false), rb::id3(second, true), ssnd()}));
    REQUIRE(field_of(w.bytes(), Field::Title) == "id3title");
    const EditSet e = set(Field::Album, "L");
    const Result r = plan_for(w, e, drop_secondaries());
    REQUIRE(ids(r.form) == "COMM|id3 |ID3 |SSND");
    CHECK(payload(r.file, r.form.chunks[2]) == second);
    CHECK(field_of(r.file, Field::Title) == "id3title");
    Aiff back(r.file);
    CHECK(field_of(back.id3_tag(), Field::Title) == "<none>");       // F1: it reads on from the second chunk, which stays
    CHECK(field_of(back.id3_tag(), Field::Comment) == "note");
    CHECK(field_of(back.id3_tag(), Field::Album) == "L");
    check_unedited_read_the_same(w.bytes(), r.file, e);
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: Remove - Year and Date are one field, the parts of a number stay together, what the primary holds stays (E1)", "[aiffplan][id3]") {
    const Bytes v1 = writecheck::id3v1_tag("", "");
    {   // an edit of the Year is not undone by the Date the ID3v1 tag shows
        Aiff w(cat({aiff({comm(), rb::id3(frames_tag({{"TIT2", "t"}}), true), ssnd()}), v1}));
        REQUIRE(field_of(w.bytes(), Field::Date) == "1999");
        const Result r = plan_for(w, set(Field::Year, "2001"), drop_secondaries());
        CHECK(field_of(r.file, Field::Year) == "2001");
        CHECK(field_of(r.file, Field::Date) == "2001");
        CHECK_FALSE(has_warning(r.plan, "Year and Date"));
        check_verified(w, r.plan);
    }
    {   // both move as one, without a warning
        Aiff w(cat({aiff({comm(), rb::id3(frames_tag({{"TIT2", "t"}}), true), ssnd()}), v1}));
        const EditSet e = set(Field::Title, "x");
        const Result r = plan_for(w, e, drop_secondaries());
        CHECK(field_of(r.file, Field::Year) == "1999");
        CHECK(field_of(r.file, Field::Date) == "1999");
        CHECK_FALSE(has_warning(r.plan, "Year and Date"));
        check_unedited_read_the_same(w.bytes(), r.file, e);
        check_verified(w, r.plan);
    }
    {   // a full date: Date stands for both, so the writer is not told to set two different values
        const Bytes tag = frames_tag({{"TPE1", "a"}});
        Aiff w(cat({tag, aiff({comm(), rb::id3(frames_tag({{"TDRC", "2001-05-06"}}), true), ssnd()})}));
        REQUIRE(field_of(w.bytes(), Field::Year) == "2001");
        const Result r = plan_for(w, set(Field::Album, "L"), drop_secondaries(), tag.size());
        CHECK(field_of(r.file, Field::Year) == "2001");
        CHECK_FALSE(has_warning(r.plan, "Year and Date"));
        check_verified(w, r.plan);
    }
    {   // the number and its total, from a chunk that is dropped
        const Bytes tag = frames_tag({{"TPE1", "a"}});
        Aiff w(cat({tag, aiff({comm(), rb::id3(frames_tag({{"TRCK", "3/12"}, {"TPOS", "1/2"}}), true), ssnd()})}));
        const EditSet e = set(Field::Album, "L");
        const Result r = plan_for(w, e, drop_secondaries(), tag.size());
        CHECK(field_of(r.file, Field::Track) == "3");
        CHECK(field_of(r.file, Field::TrackTotal) == "12");
        check_unedited_read_the_same(w.bytes(), r.file, e);
        check_verified(w, r.plan);
    }
    {   // an edit of the number keeps the total the reader shows
        const Bytes tag = frames_tag({{"TPE1", "a"}});
        Aiff w(cat({tag, aiff({comm(), rb::id3(frames_tag({{"TRCK", "3/12"}}), true), ssnd()})}));
        const Result r = plan_for(w, set(Field::Track, "5"), drop_secondaries(), tag.size());
        CHECK(field_of(r.file, Field::Track) == "5");
        CHECK(field_of(r.file, Field::TrackTotal) == "12");
        check_verified(w, r.plan);
    }
    {   // what the primary holds is not overwritten by another tag's value
        Aiff w(cat({aiff({comm(), name("name"), rb::id3(frames_tag({{"TIT2", "primary"}}), true), ssnd()}), v1_with_title("v1")}));
        const Result r = plan_for(w, set(Field::Album, "L"), drop_secondaries());
        CHECK(field_of(r.file, Field::Title) == "primary");
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: Remove - the ReplayGain and the rating of a dropped tag move as every other field (R5)", "[aiffplan][front][rating]") {
    Bytes data = ib::b({0});
    ib::put(data, ib::text("REPLAYGAIN_TRACK_GAIN"));
    data.push_back(std::byte{0});
    ib::put(data, ib::text("-1.0 dB"));
    Bytes frames = ib::frame("TXXX", data, 0, 3);
    ib::put(frames, ib::frame("POPM", ib::b({'a', 0, 77}), 0, 3));
    const Bytes gain = ib::tag_bytes(3, 0, frames, 100);
    const Bytes tag = frames_tag({{"TPE1", "a"}});
    Aiff w(cat({tag, aiff({comm(), rb::id3(gain, true), ssnd()})}));
    REQUIRE(field_of(w.bytes(), Field::ReplayGainTrack) == "-1.0 dB");
    const Result r = plan_for(w, set(Field::Album, "L"), drop_secondaries(), tag.size());
    CHECK(field_of(r.file, Field::Album) == "L");
    CHECK(field_of(r.file, Field::ReplayGainTrack) == "-1.0 dB");
    CHECK(field_of(r.file, Field::Rating) == "77");
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: Remove - a field read from a tag that stays is left alone: no new chunk, no growth, no refusal (F1)", "[aiffplan][id3]") {
    {   // NAME and an APE Album: the Album reads on from the APE tag
        Aiff w(cat({aiff({comm(), name("Old"), junk(100), ssnd()}), writecheck::ape_tag("Album", "Ape album")}));
        const EditSet e = set(Field::Title, "New");
        const Result r = plan_for(w, e, drop_secondaries());
        CHECK(ids(r.form) == "COMM|NAME|JUNK|SSND");
        CHECK(r.file.size() == w.bytes().size());
        CHECK(Aiff(r.file).id3_tag() == nullptr);
        CHECK(field_of(r.file, Field::Album) == "Ape album");
        check_unedited_read_the_same(w.bytes(), r.file, e);
        check_verified(w, r.plan);
    }
    {   // NAME and a malformed APE Track: not at risk, so it refuses nothing
        Aiff w(cat({aiff({comm(), name("Old"), ssnd()}), writecheck::ape_tag("Track", "1/2/3")}));
        const EditSet e = set(Field::Title, "New");
        CHECK(plan_status(w.bytes(), e, drop_secondaries()) == AG4_OK);
        const Result r = plan_for(w, e, drop_secondaries());
        CHECK(Aiff(r.file).id3_tag() == nullptr);
        check_unedited_read_the_same(w.bytes(), r.file, e);
        check_verified(w, r.plan);
    }
    {   // two ID3 chunks with a malformed TRCK in the second
        const Bytes second = frames_tag({{"TRCK", "1/2/3"}});
        Aiff w(aiff({comm(), rb::id3(frames_tag({{"TIT2", "Old"}}), true), rb::id3(second, true), ssnd()}));
        const EditSet e = set(Field::Title, "New");
        CHECK(plan_status(w.bytes(), e, drop_secondaries()) == AG4_OK);
        const Result r = plan_for(w, e, drop_secondaries());
        REQUIRE(ids(r.form) == "COMM|ID3 |ID3 |SSND");
        CHECK(payload(r.file, r.form.chunks[2]) == second);
        CHECK(text_of(Aiff(r.file).id3_tag(), "TRCK") == "<none>");
        check_unedited_read_the_same(w.bytes(), r.file, e);
        check_verified(w, r.plan);
    }
    {   // the first chunk next to a front tag is dropped and moves; the second stays and does not
        const Bytes tag = frames_tag({{"TPE1", "f"}});
        Aiff w(cat({tag, aiff({comm(), rb::id3(frames_tag({{"TALB", "first"}}), true), rb::id3(frames_tag({{"TCOM", "second"}}), true), ssnd()})}));
        const EditSet e = set(Field::Title, "New");
        const Result r = plan_for(w, e, drop_secondaries(), tag.size());
        Aiff back(r.file);
        CHECK(field_of(front_of(back), Field::Album) == "first");
        CHECK(field_of(front_of(back), Field::Composer) == "<none>");
        check_unedited_read_the_same(w.bytes(), r.file, e);
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: Remove - the reader's precedence decides where a field is read from, not the order of the file (F1)", "[aiffplan][id3]") {
    {   // the ID3v1 tag is dropped and holds the Title too, but the reader takes it from the APE tag, which stays: it does not move, and the Album of the ID3v1 tag does
        Aiff w(cat({aiff({comm(), rb::id3(frames_tag({{"TPE1", "a"}}), true), ssnd()}), writecheck::ape_tag("Title", "Ape title"), writecheck::id3v1_tag("v1 title", "", 0, 255)}));
        REQUIRE(field_of(w.bytes(), Field::Title) == "Ape title");
        const EditSet e = set(Field::Artist, "b");
        const Result r = plan_for(w, e, drop_secondaries());
        Aiff back(r.file);
        CHECK(back.first(TagType::Id3v1) == nullptr);
        CHECK(field_of(back.id3_tag(), Field::Title) == "<none>");
        CHECK(field_of(back.id3_tag(), Field::Album) == "Old album");
        check_unedited_read_the_same(w.bytes(), r.file, e);
        check_verified(w, r.plan);
    }
    {   // the other way round: the ID3 chunk behind the front tag is dropped and the reader takes the Title from it, although an APE tag that stays holds it too
        const Bytes tag = frames_tag({{"TPE1", "f"}});
        Aiff w(cat({tag, aiff({comm(), rb::id3(frames_tag({{"TIT2", "chunk title"}}), true), ssnd()}), writecheck::ape_tag("Title", "Ape title")}));
        REQUIRE(field_of(w.bytes(), Field::Title) == "chunk title");
        const EditSet e = set(Field::Artist, "b");
        const Result r = plan_for(w, e, drop_secondaries(), tag.size());
        CHECK(field_of(front_of(Aiff(r.file)), Field::Title) == "chunk title");
        check_unedited_read_the_same(w.bytes(), r.file, e);
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: Remove - what a dropped ID3v1 tag holds still moves, also for the removal of a field it does not hold (F1, E1)", "[aiffplan]") {
    Bytes v1 = writecheck::id3v1_tag("v1 title", "v1 artist", 0, 255);
    std::fill(v1.begin() + 63, v1.begin() + 125, std::byte{0});
    Aiff w(cat({aiff({comm(), ssnd()}), v1}));
    const EditSet e = removal(Field::Album);
    const Result r = plan_for(w, e, drop_secondaries());
    Aiff back(r.file);
    CHECK(back.first(TagType::Id3v1) == nullptr);
    CHECK(ids(r.form) == "COMM|NAME|AUTH|JUNK|SSND");
    CHECK(chunk_text(r, "NAME") == "v1 title");
    CHECK(chunk_text(r, "AUTH") == "v1 artist");
    check_unedited_read_the_same(w.bytes(), r.file, e);
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: Remove - every field no edit names reads the same, whether its tag is dropped or stays (F1)", "[aiffplan][id3]") {
    const Bytes rich = frames_tag({{"TIT2", "c title"}, {"TPE1", "c artist"}, {"TALB", "c album"}, {"TPE2", "c albumartist"}, {"TCOM", "c composer"}, {"TCON", "Rock"}, {"TYER", "1999"}, {"TRCK", "3/12"},
                                   {"TPOS", "1/2"}, {"TCOP", "c copyright"}, {"TSSE", "c encoder"}, {"TBPM", "120"}, {"TSRC", "ISRC1"}, {"TCMP", "1"}});
    const Bytes other = frames_tag({{"TPE1", "other artist"}});
    const Bytes v1 = writecheck::id3v1_tag();
    const Bytes ape = writecheck::ape_tag("Album", "Ape album");
    const Bytes text = aiff({comm(), name("name"), auth("auth"), anno("note"), ssnd()});
    const std::vector<std::pair<const char*, Bytes>> files = {
        {"front, chunk", cat({other, aiff({comm(), rb::id3(rich, true), ssnd()})})},
        {"front, chunk, ape", cat({other, aiff({comm(), rb::id3(rich, true), ssnd()}), ape})},
        {"front, text", cat({other, text})},
        {"front, v1", cat({other, aiff({comm(), ssnd()}), v1})},
        {"chunk, second chunk", aiff({comm(), rb::id3(other, true), rb::id3(rich, true), ssnd()})},
        {"chunk, text, v1", cat({aiff({comm(), name("name"), rb::id3(other, true), ssnd()}), v1})},
        {"text, ape", cat({text, ape})},
        {"text, v1", cat({text, v1})},
        {"text, ape, v1", cat({text, ape, v1})},
        {"v1 alone", cat({aiff({comm(), ssnd()}), v1})},
        {"ape alone", cat({aiff({comm(), ssnd()}), ape})},
    };
    EditSet removed;
    removed.remove(Field::Composer);
    for (const auto& [what, file] : files)
        for (const EditSet& e : {set(Field::Title, "New"), set(Field::Bpm, "99"), removed}) {
            INFO(what << ", edit of field " << static_cast<int>(e.edits()[0].field));
            Aiff w(file);
            const MemorySource src = w.source();
            const WritePlan plan = plan_aiff_save(w.model(), src, e, drop_secondaries());
            check_unedited_read_the_same(w.bytes(), apply_plan(plan, w.bytes()), e);
            check_verified(w, plan);
        }
}

namespace {

// Every warning that names the field.
size_t warnings_about(const WritePlan& p, const std::string& field) {
    return static_cast<size_t>(std::count_if(p.warnings.begin(), p.warnings.end(), [&](const std::string& w) { return w.find(field) != std::string::npos; }));
}

// An ID3v2.3 tag with TIT2 "x" and a UTF-16 TALB of two CJK characters.
Bytes cjk_album_tag() {
    Bytes body;
    ib::put(body, ib::frame("TIT2", ib::b({0, 'x'}), 0, 3));
    ib::put(body, ib::frame("TALB", ib::b({1, 0xFF, 0xFE, 0xE5, 0x65, 0x2C, 0x67}), 0, 3));
    return ib::tag_bytes(3, 0, body, 400);
}

const std::string kCjk = "\xE6\x97\xA5\xE6\x9C\xAC";

ConfigValues latin1_with(int64_t policy) {
    ConfigValues c;
    c.assign_int(AG4_OPT_SECONDARY_TAGS, policy);
    c.assign_int(AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_LATIN1);
    c.validate();
    return c;
}

}  // namespace

TEST_CASE("aiff plan: Remove - of 1/2/3 the number moves and the total is left out with one warning naming it (F2)", "[aiffplan][front]") {
    const Bytes tag = frames_tag({{"TPE1", "f"}});
    Aiff w(cat({tag, aiff({comm(), rb::id3(frames_tag({{"TRCK", "1/2/3"}, {"TPOS", "4/5/6"}, {"TCOM", "c"}}), true), ssnd()})}));
    const EditSet e = set(Field::Album, "L");
    CHECK(plan_status(w.bytes(), e, drop_secondaries()) == AG4_OK);
    const Result r = plan_for(w, e, drop_secondaries(), tag.size());
    CHECK(ids(r.form) == "COMM|SSND");
    CHECK(text_of(front_of(Aiff(r.file)), "TRCK") == "1");
    CHECK(text_of(front_of(Aiff(r.file)), "TPOS") == "4");
    CHECK(field_of(r.file, Field::Track) == "1");
    CHECK(field_of(r.file, Field::Disc) == "4");
    CHECK(field_of(r.file, Field::TrackTotal) == "<none>");
    CHECK(field_of(r.file, Field::DiscTotal) == "<none>");
    CHECK(field_of(r.file, Field::Composer) == "c");
    CHECK(warnings_about(r.plan, "TrackTotal") == 1);
    CHECK(warnings_about(r.plan, "DiscTotal") == 1);
    CHECK(r.plan.warnings.size() == 2);
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: Remove - a value Id3v2Encoding cannot represent is left out with one warning naming it (F2)", "[aiffplan][front]") {
    const Bytes tag = frames_tag({{"TPE1", "f"}});
    Aiff w(cat({tag, aiff({comm(), rb::id3(cjk_album_tag(), true), ssnd()})}));
    REQUIRE(field_of(w.bytes(), Field::Album) == kCjk);
    const ConfigValues c = latin1_with(AG4_SECONDARY_REMOVE);
    const EditSet e = set(Field::Composer, "L");
    CHECK(plan_status(w.bytes(), e, c) == AG4_OK);
    const Result r = plan_for(w, e, c, tag.size());
    CHECK(ids(r.form) == "COMM|SSND");
    CHECK(field_of(r.file, Field::Album) == "<none>");
    CHECK(field_of(r.file, Field::Title) == "x");
    CHECK(warnings_about(r.plan, "Album") == 1);
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: a value that is set keeps refusing; only unedited values are left out (F2)", "[aiffplan][front]") {
    const Bytes tag = frames_tag({{"TPE1", "f"}});
    const Bytes file = cat({tag, aiff({comm(), rb::id3(cjk_album_tag(), true), ssnd()})});
    CHECK(plan_status(file, set(Field::Album, kCjk), latin1_with(AG4_SECONDARY_REMOVE)) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(plan_status(file, set(Field::Title, kCjk), latin1_with(AG4_SECONDARY_REMOVE)) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(plan_status(file, set(Field::TrackTotal, "2/3"), drop_secondaries()) == AG4_INVALID_ARGUMENT);
    CHECK(plan_status(file, set(Field::Track, "1/2/3"), drop_secondaries()) == AG4_INVALID_ARGUMENT);
    CHECK(plan_status(file, set(Field::DiscTotal, "2/3"), drop_secondaries()) == AG4_INVALID_ARGUMENT);
    CHECK(plan_status(file, set(Field::Disc, "1/2/3"), drop_secondaries()) == AG4_INVALID_ARGUMENT);
    CHECK(plan_status(aiff({comm(), name("n"), ssnd()}), set(Field::Album, kCjk), latin1_with(AG4_SECONDARY_REMOVE)) == AG4_VALUE_NOT_REPRESENTABLE);
}

TEST_CASE("aiff plan: a text value a new ID3 chunk cannot represent stays in the text and is left out of the chunk (F2, P1)", "[aiffplan][id3]") {
    Aiff w(aiff({comm(), name("\x80uro"), ssnd()}));   // Windows-1252: U+20AC
    const std::string euro = "\xE2\x82\xAC" "uro";
    REQUIRE(field_of(w.bytes(), Field::Title) == euro);
    for (const int64_t policy : {AG4_SECONDARY_LEAVE, AG4_SECONDARY_SYNC_EXISTING}) {
        const ConfigValues c = latin1_with(policy);
        const EditSet e = set(Field::Album, "L");
        CHECK(plan_status(w.bytes(), e, c) == AG4_OK);
        const Result r = plan_for(w, e, c);
        Aiff back(r.file);
        CHECK(field_of(back.id3_tag(), Field::Title) == "<none>");
        CHECK(field_of(back.id3_tag(), Field::Album) == "L");
        CHECK(field_of(r.file, Field::Title) == euro);
        CHECK(warnings_about(r.plan, "Title") == 1);
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: Remove - the limit of a tag is no value that is left out: the moved values above MaxTagSize stay a refusal (F2)", "[aiffplan][front]") {
    const Bytes tag = frames_tag({{"TPE1", "f"}}, 0);
    Aiff w(cat({tag, aiff({comm(), rb::id3(frames_tag({{"TCOM", std::string(3000, 'c')}}), true), ssnd()})}));
    const MemorySource src = w.source();
    const WritePlan plan = plan_aiff_save(w.model(), src, set(Field::Album, "L"), drop_secondaries());
    Limits small;
    small.max_tag_size = 2000;
    AudioRanges audio = w.model().audio_ranges;
    audio.exact = true;
    CHECK(status_of([&] { verify_plan(plan, w.model(), audio, small); }) == AG4_LIMIT_EXCEEDED);
}

TEST_CASE("aiff plan: a field set to \"\" that still reads gives one warning naming it (F3)", "[aiffplan][id3]") {
    {   // the text under Leave next to a new ID3 chunk
        Aiff w(aiff({comm(), name("One"), auth("a"), ssnd()}));
        EditSet e;
        e.set(Field::Title, "");
        e.set(Field::Album, "x");
        const Result r = plan_for(w, e, keep_all());
        CHECK(field_of(r.file, Field::Title) == "One");
        CHECK(warnings_about(r.plan, "Title") == 1);
        CHECK(has_warning(r.plan, "text chunk still holds Title"));
        Aiff back(r.file);
        CHECK(text_of(back.id3_tag(), "TIT2") == "<none>");
        CHECK(text_of(back.id3_tag(), "TPE1") == "a");   // P1 as ever
        check_verified(w, r.plan);
    }
    {   // the text under Leave next to an existing ID3 chunk, which keeps the empty frame
        Aiff w(aiff({comm(), name("One"), rb::id3(frames_tag({{"TIT2", "Id3"}}), true), ssnd()}));
        const Result r = plan_for(w, set(Field::Title, ""), keep_all());
        CHECK(field_of(r.file, Field::Title) == "One");
        CHECK(warnings_about(r.plan, "Title") == 1);
        CHECK(text_of(Aiff(r.file).id3_tag(), "TIT2") == "");
        check_verified(w, r.plan);
    }
    {   // SyncExisting takes the removal into the text (E2): it reads empty, no warning
        Aiff w(aiff({comm(), name("One"), rb::id3(frames_tag({{"TIT2", "Id3"}}), true), ssnd()}));
        const Result r = plan_for(w, set(Field::Title, ""));
        CHECK(field_of(r.file, Field::Title) == "<none>");
        CHECK(warnings_about(r.plan, "Title") == 0);
        check_verified(w, r.plan);
    }
    {   // a second ID3 chunk under every policy, one warning
        Aiff w(aiff({comm(), name("One"), rb::id3(frames_tag({{"TIT2", "Id3"}}), true), rb::id3(frames_tag({{"TIT2", "second"}}), true), ssnd()}));
        for (const ConfigValues& c : {ConfigValues(), keep_all(), drop_secondaries()}) {
            const Result r = plan_for(w, set(Field::Title, ""), c);
            CHECK(field_of(r.file, Field::Title) == "second");
            CHECK(warnings_about(r.plan, "Title") == 1);
            check_verified(w, r.plan);
        }
    }
}

TEST_CASE("aiff plan: no new ID3 chunk is created only for \"\" (F3)", "[aiffplan]") {
    EditSet both;
    both.set(Field::Title, "");
    both.set(Field::Album, "");
    {   // a bare file: the size does not change, the info of a removal as E2 has it
        Aiff w(aiff({comm(), ssnd()}));
        for (const ConfigValues& c : {ConfigValues(), keep_all(), drop_secondaries()}) {
            const Result r = plan_for(w, both, c);
            CHECK(r.file == w.bytes());
            CHECK(has_info(r.plan, "nothing to remove"));
            CHECK(r.plan.warnings.empty());
            check_verified(w, r.plan);
        }
        CHECK(plan_for(w, set(Field::Album, ""), ConfigValues()).file == w.bytes());
    }
    {   // text that lacks the field: nothing to do either
        Aiff w(aiff({comm(), name("One"), ssnd()}));
        const Result r = plan_for(w, set(Field::Album, ""));
        CHECK(r.file == w.bytes());
        CHECK(has_info(r.plan, "nothing to remove"));
        check_verified(w, r.plan);
    }
    {   // "" for the Title goes from the text, the Album makes no chunk
        Aiff w(aiff({comm(), name("One"), auth("a"), ssnd()}));
        const Result r = plan_for(w, both);
        CHECK(ids(r.form) == "COMM|AUTH|JUNK|SSND");
        CHECK(field_of(r.file, Field::Title) == "<none>");
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: a newly created ID3 chunk holds no empty frames (F3)", "[aiffplan][id3]") {
    {   // ID3v1 only, Title "" under Remove
        Aiff w(cat({aiff({comm(), ssnd()}), writecheck::id3v1_tag("v1 title", "v1 artist")}));
        const EditSet e = set(Field::Title, "");
        const Result r = plan_for(w, e, drop_secondaries());
        Aiff back(r.file);
        REQUIRE(back.id3_tag());
        CHECK(text_of(back.id3_tag(), "TIT2") == "<none>");
        CHECK(text_of(back.id3_tag(), "TALB") == "Old album");
        CHECK(field_of(r.file, Field::Title) == "<none>");
        CHECK(back.first(TagType::Id3v1) == nullptr);
        check_unedited_read_the_same(w.bytes(), r.file, e);
        check_verified(w, r.plan);
    }
    {   // the chunk that a value makes: only that value
        Aiff w(aiff({comm(), ssnd()}));
        EditSet e;
        e.set(Field::Title, "");
        e.set(Field::Comment, "");
        e.set(Field::Track, "");
        e.set(Field::Year, "");
        e.set(Field::Lyrics, "");
        e.set(Field::Album, "x");
        for (const ConfigValues& c : {ConfigValues(), keep_all(), drop_secondaries()}) {
            const Result r = plan_for(w, e, c);
            Aiff back(r.file);
            REQUIRE(back.id3_tag());
            REQUIRE(back.id3_tag()->items.size() == 1);
            CHECK(text_of(back.id3_tag(), "TALB") == "x");
            check_verified(w, r.plan);
        }
    }
    {   // SyncExisting: the NAME goes, the new chunk holds no TIT2
        const Bytes v1 = v1_with_title("v1 title");
        Aiff w(cat({aiff({comm(), name("One"), ssnd()}), v1}));
        EditSet e;
        e.set(Field::Title, "");
        e.set(Field::Album, "x");
        const Result r = plan_for(w, e);
        CHECK(text_of(Aiff(r.file).id3_tag(), "TIT2") == "<none>");
        CHECK(field_of(r.file, Field::Title) == "<none>");
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: an existing ID3 chunk and a front tag keep the empty frame (F3)", "[aiffplan][id3]") {
    {
        Aiff w(aiff({comm(), rb::id3(frames_tag({{"TPE1", "a"}}), true), ssnd()}));
        const Result r = plan_for(w, set(Field::Title, ""));
        CHECK(text_of(Aiff(r.file).id3_tag(), "TIT2") == "");
        CHECK(field_of(r.file, Field::Title) == "<none>");
        check_verified(w, r.plan);
    }
    {
        const Bytes tag = frames_tag({{"TPE1", "a"}});
        Aiff w(cat({tag, aiff({comm(), ssnd()})}));
        const Result r = plan_for(w, set(Field::Title, ""), ConfigValues(), tag.size());
        CHECK(text_of(front_of(Aiff(r.file)), "TIT2") == "");
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: Remove - a set Track or Disc with a slash reads as set: the total of a dropped tag is not taken (I3)", "[aiffplan][front]") {
    const Bytes tag = frames_tag({{"TPE1", "f"}});
    Aiff w(cat({tag, aiff({comm(), rb::id3(frames_tag({{"TRCK", "3/9"}, {"TPOS", "1/3"}}), true), ssnd()})}));
    {
        const Result r = plan_for(w, set(Field::Track, "5/12"), drop_secondaries(), tag.size());
        CHECK(field_of(r.file, Field::Track) == "5");
        CHECK(field_of(r.file, Field::TrackTotal) == "12");
        CHECK(field_of(r.file, Field::DiscTotal) == "3");   // the other pair moves
        check_verified(w, r.plan);
    }
    {
        const Result r = plan_for(w, set(Field::Track, "5/"), drop_secondaries(), tag.size());
        CHECK(field_of(r.file, Field::Track) == "5");
        CHECK(field_of(r.file, Field::TrackTotal) == "<none>");
        check_verified(w, r.plan);
    }
    {
        const Result r = plan_for(w, set(Field::Disc, "2/7"), drop_secondaries(), tag.size());
        CHECK(field_of(r.file, Field::Disc) == "2");
        CHECK(field_of(r.file, Field::DiscTotal) == "7");
        CHECK(field_of(r.file, Field::TrackTotal) == "9");
        check_verified(w, r.plan);
    }
    {   // without a slash the number keeps the total the reader shows
        const Result r = plan_for(w, set(Field::Disc, "2"), drop_secondaries(), tag.size());
        CHECK(field_of(r.file, Field::Disc) == "2");
        CHECK(field_of(r.file, Field::DiscTotal) == "3");
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: a Comment of \"\" removes every COMT and ANNO and reads empty (E2)", "[aiffplan]") {
    const EditSet e = set(Field::Comment, "");
    {
        Aiff w(aiff({comm(), rb::comt({{7, 0, "c"}}), anno("a"), ssnd()}));
        const Result r = plan_for(w, e);
        CHECK(ids(r.form) == "COMM|SSND");
        CHECK(field_of(r.file, Field::Comment) == "<none>");
        check_verified(w, r.plan);
        check_second_save_changes_nothing(r, e);
    }
    {
        Aiff w(aiff({comm(), anno("a"), anno("b"), ssnd()}));
        const Result r = plan_for(w, e);
        CHECK(ids(r.form) == "COMM|SSND");
        CHECK(field_of(r.file, Field::Comment) == "<none>");
        check_verified(w, r.plan);
    }
    {   // a further COMT goes with its info (A13)
        Aiff w(aiff({comm(), rb::comt({{7, 0, "c"}}), ssnd(), rb::comt({{8, 0, "d"}})}));
        const Result r = plan_for(w, e);
        CHECK(ids(r.form) == "COMM|SSND");
        CHECK(has_info(r.plan, "COMT"));
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: a Comment of \"\" twice does not grow the file (E2)", "[aiffplan]") {
    const EditSet e = set(Field::Comment, "");
    Aiff w(aiff({comm(), anno(""), ssnd()}));
    const Result one = plan_for(w, e);
    CHECK(ids(one.form) == "COMM|SSND");
    CHECK(one.file.size() < w.bytes().size());
    check_verified(w, one.plan);
    Aiff back(one.file);
    const Result two = plan_for(back, e);
    CHECK(two.file == one.file);
    check_verified(back, two.plan);
    Aiff again(two.file);
    const Result three = plan_for(again, e);
    CHECK(three.file == one.file);
    CHECK(all_copies(three.plan));
}

TEST_CASE("aiff plan: a Title of \"\" drops every NAME, also a further one, with the info of A8 (E2)", "[aiffplan]") {
    Aiff w(aiff({comm(), name("One"), name("Two"), auth("a"), ssnd()}));
    const EditSet e = set(Field::Title, "");
    const Result r = plan_for(w, e);
    CHECK(find(r.form, "NAME") == nullptr);
    CHECK(find(r.form, "AUTH") != nullptr);
    CHECK(has_info(r.plan, "NAME"));
    CHECK(field_of(r.file, Field::Title) == "<none>");
    check_verified(w, r.plan);
    check_second_save_changes_nothing(r, e);
    // Artist and Copyright the same way; a further run is reached too
    Aiff other(aiff({comm(), auth("a"), rb::Chunk{"APPL", b("ab"), {}}, rb::text("(c) ", "c"), ssnd()}));
    EditSet two;
    two.set(Field::Artist, "");
    two.set(Field::Copyright, "");
    const Result s = plan_for(other, two);
    CHECK(ids(s.form) == "COMM|APPL|SSND");
    check_verified(other, s.plan);
}

TEST_CASE("aiff plan: \"\" reaches a further run and a further chunk (E2)", "[aiffplan]") {
    const rb::Chunk appl{"APPL", b("ab"), {}};
    {   // the second NAME stands behind another chunk: a further chunk, which would read as the first once the first is gone
        Aiff w(aiff({comm(), name("One"), appl, name("Two"), ssnd()}));
        const EditSet e = set(Field::Title, "");
        const Result r = plan_for(w, e);
        CHECK(ids(r.form) == "COMM|APPL|SSND");
        CHECK(has_info(r.plan, "NAME"));
        CHECK(field_of(r.file, Field::Title) == "<none>");
        check_verified(w, r.plan);
        check_second_save_changes_nothing(r, e);
    }
    {   // an ANNO in each run
        Aiff w(aiff({comm(), anno("a"), appl, anno("b"), ssnd()}));
        const Result r = plan_for(w, set(Field::Comment, ""));
        CHECK(ids(r.form) == "COMM|APPL|SSND");
        CHECK(field_of(r.file, Field::Comment) == "<none>");
        check_verified(w, r.plan);
    }
    {   // the COMT in a later run than the ANNO
        Aiff w(aiff({comm(), anno("a"), appl, rb::comt({{7, 0, "c"}}), ssnd()}));
        const Result r = plan_for(w, set(Field::Comment, ""));
        CHECK(ids(r.form) == "COMM|APPL|SSND");
        CHECK(field_of(r.file, Field::Comment) == "<none>");
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: \"\" on a file without tags writes nothing, with the info of a removal (E2)", "[aiffplan]") {
    Aiff w(aiff({comm(), ssnd()}));
    for (const Field f : {Field::Title, Field::Artist, Field::Copyright, Field::Comment}) {
        const Result r = plan_for(w, set(f, ""));
        CHECK(all_copies(r.plan));
        CHECK(r.file == w.bytes());
        CHECK(has_info(r.plan, "nothing to remove"));
        check_verified(w, r.plan);
    }
    // next to a value: only the value makes a chunk
    EditSet e;
    e.set(Field::Title, "");
    e.set(Field::Artist, "a");
    const Result r = plan_for(w, e);
    CHECK(ids(r.form) == "COMM|AUTH|JUNK|SSND");
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: \"\" as a secondary removes from the text; an ID3 primary is not changed by E2 (E2)", "[aiffplan][id3]") {
    Aiff w(aiff({comm(), name("Old"), rb::comt({{7, 0, "c"}}), anno("a"), ssnd(), rb::id3(frames_tag({{"TIT2", "Id3"}, {"TALB", "Alb"}}), true)}));
    {
        const Result r = plan_for(w, set(Field::Title, ""));
        CHECK(find(r.form, "NAME") == nullptr);
        CHECK(field_of(r.file, Field::Title) == "<none>");
        check_verified(w, r.plan);
    }
    {
        const Result r = plan_for(w, set(Field::Comment, ""));
        CHECK(ids(r.form) == "COMM|NAME|JUNK|SSND|ID3 ");   // the rest of the window (A9)
        CHECK(field_of(r.file, Field::Comment) == "<none>");
        check_verified(w, r.plan);
    }
    {   // the ID3 tag goes on as today: an empty frame, which reads empty
        const Result r = plan_for(w, set(Field::Album, ""));
        Aiff back(r.file);
        CHECK(text_of(back.id3_tag(), "TALB") == "");
        CHECK(field_of(r.file, Field::Album) == "<none>");
        check_verified(w, r.plan);
    }
    {   // a field the text lacks: "" on a file without tags makes no ID3 chunk (F3)
        Aiff bare(aiff({comm(), ssnd()}));
        const Result r = plan_for(bare, set(Field::Album, ""));
        CHECK(ids(r.form) == "COMM|SSND");
        check_verified(bare, r.plan);
    }
}

namespace {

size_t warnings_naming(const WritePlan& p, const std::string& field) {
    return static_cast<size_t>(std::count_if(p.warnings.begin(), p.warnings.end(), [&](const std::string& w) { return w.find("still holds " + field) != std::string::npos; }));
}

}  // namespace

TEST_CASE("aiff plan: a removed field that still reads gives one warning naming it; a field that reads empty gives none (E3)", "[aiffplan][id3]") {
    const Bytes title_tag = frames_tag({{"TIT2", "tag title"}});
    const Bytes other_tag = frames_tag({{"TPE1", "tag artist"}});
    const Bytes v1 = v1_with_title("v1 title");
    const Bytes ape = writecheck::ape_tag("Title", "ape title");
    const Bytes text_form = aiff({comm(), name("x"), ssnd()});
    const Bytes id3_and_text = aiff({comm(), name("x"), rb::id3(title_tag, true), ssnd()});
    const Bytes two_id3 = aiff({comm(), rb::id3(title_tag, true), rb::id3(frames_tag({{"TIT2", "second"}}), true), ssnd()});
    const Bytes plain = aiff({comm(), ssnd()});
    const std::vector<std::pair<const char*, Bytes>> files = {
        {"text", text_form},
        {"text, v1", cat({text_form, v1})},
        {"text, ape", cat({text_form, ape})},
        {"id3 and text", id3_and_text},
        {"id3 and text, v1", cat({id3_and_text, v1})},
        {"two id3", two_id3},
        {"no tag, v1", cat({plain, v1})},
        {"no tag, ape", cat({plain, ape})},
        {"front and text", cat({title_tag, text_form})},
        {"front without the field and text", cat({other_tag, text_form})},
        {"front and id3", cat({title_tag, aiff({comm(), rb::id3(title_tag, true), ssnd()})})},
        {"front and two id3", cat({title_tag, two_id3})},
    };
    EditSet alone, with_album, empty, empty_with_album;
    alone.remove(Field::Title);
    with_album.remove(Field::Title);
    with_album.set(Field::Album, "L");
    empty.set(Field::Title, "");   // F3
    empty_with_album.set(Field::Title, "");
    empty_with_album.set(Field::Album, "L");
    for (const auto& [what, file] : files)
        for (const int64_t policy : {AG4_SECONDARY_SYNC_EXISTING, AG4_SECONDARY_LEAVE, AG4_SECONDARY_REMOVE})
            for (const EditSet* e : {&alone, &with_album, &empty, &empty_with_album}) {
                INFO(what << ", policy " << policy << ", edits " << (e == &alone ? "removal" : e == &with_album ? "removal, Album" : e == &empty ? "empty" : "empty, Album"));
                Aiff w(file);
                const MemorySource src = w.source();
                const WritePlan plan = plan_aiff_save(w.model(), src, *e, with_int(AG4_OPT_SECONDARY_TAGS, policy));
                const Bytes after = apply_plan(plan, w.bytes());
                const bool reads = field_of(after, Field::Title) != "<none>";
                CHECK(warnings_naming(plan, "Title") == (reads ? 1u : 0u));
                check_verified(w, plan);
            }
}

TEST_CASE("aiff plan: the warning of E3 next to an existing primary under Leave: NAME beside an ID3 chunk with the Title (E3)", "[aiffplan][id3]") {
    Aiff w(aiff({comm(), name("x"), rb::id3(frames_tag({{"TIT2", "tag"}}), true), ssnd()}));
    const Result r = plan_for(w, removal(Field::Title), keep_all());
    CHECK(has_warning(r.plan, "text chunk still holds Title"));
    CHECK(field_of(r.file, Field::Title) == "x");
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: the warning of E3 names the tag the field is read from, not the first holder in the file (M1)", "[aiffplan][id3]") {
    {   // a NAME stands in front of the second ID3 chunk, but the reader asks the ID3 chunk first
        Aiff w(aiff({comm(), name("x"), rb::id3(frames_tag({{"TPE1", "a"}}), true), rb::id3(frames_tag({{"TIT2", "second"}}), true), ssnd()}));
        const Result r = plan_for(w, removal(Field::Title), keep_all());
        CHECK(field_of(r.file, Field::Title) == "second");
        CHECK(warnings_naming(r.plan, "Title") == 1);
        CHECK(has_warning(r.plan, "a second ID3 chunk still holds Title"));
        check_verified(w, r.plan);
    }
    {   // two tags behind the form that stay under Leave: the reader asks the APE tag before the ID3v1 tag
        Aiff w(cat({aiff({comm(), rb::id3(frames_tag({{"TIT2", "t"}}), true), ssnd()}), writecheck::ape_tag("Title", "ape"), writecheck::id3v1_tag("v1 title", "", 0, 255)}));
        const Result r = plan_for(w, removal(Field::Title), keep_all());
        CHECK(field_of(r.file, Field::Title) == "ape");
        CHECK(warnings_naming(r.plan, "Title") == 1);
        CHECK(has_warning(r.plan, "APE tag still holds Title"));
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: \"\" with the text as the primary counts as a removal for the warning of E3 (E2, E3)", "[aiffplan]") {
    const Bytes v1 = v1_with_title("v1 title");
    Aiff w(cat({aiff({comm(), name("x"), ssnd()}), v1}));
    const Result r = plan_for(w, set(Field::Title, ""), keep_all());
    CHECK(find(r.form, "NAME") == nullptr);
    CHECK(has_warning(r.plan, "ID3v1 tag still holds Title"));
    CHECK(field_of(r.file, Field::Title) == "v1 title");
    check_verified(w, r.plan);
    // SyncExisting clears the ID3v1 tag too: it reads empty, no warning
    const Result s = plan_for(w, set(Field::Title, ""));
    CHECK(warnings_naming(s.plan, "Title") == 0);
    CHECK(field_of(s.file, Field::Title) == "<none>");
    check_verified(w, s.plan);
    // no text at all
    Aiff bare(cat({aiff({comm(), ssnd()}), v1}));
    const Result t = plan_for(bare, set(Field::Title, ""), keep_all());
    CHECK(has_warning(t.plan, "ID3v1 tag still holds Title"));
    CHECK(t.file == bare.bytes());
    check_verified(bare, t.plan);
}

TEST_CASE("aiff plan: a rewrite that loses bytes behind the tag in the ID3 chunk gives one info with their count, zero bytes none (E4)", "[aiffplan][id3]") {
    const Bytes tag = frames_tag({{"TIT2", "Old"}}, 100);
    const Bytes keep = cat({tag, b("KEEPME!!")});
    const auto infos_about = [](const WritePlan& p) { return std::count_if(p.infos.begin(), p.infos.end(), [](const std::string& s) { return s.find("behind its tag") != std::string::npos; }); };
    {   // the primary
        Aiff w(aiff({comm(), rb::id3(keep, true), ssnd()}));
        const Result r = plan_for(w, set(Field::Title, "New"));
        CHECK(infos_about(r.plan) == 1);
        CHECK(has_info(r.plan, "8 bytes behind its tag"));
        check_verified(w, r.plan);
    }
    {   // lower case, in place within the chunk
        Aiff w(aiff({comm(), rb::id3(keep, false), ssnd()}));
        const Result r = plan_for(w, set(Field::Title, "N"));
        CHECK(has_info(r.plan, "8 bytes behind its tag"));
        check_verified(w, r.plan);
    }
    {   // only the last byte is not zero: all of them count
        Bytes tail(16, std::byte{0});
        tail.back() = std::byte{1};
        Aiff w(aiff({comm(), rb::id3(cat({tag, tail}), true), ssnd()}));
        const Result r = plan_for(w, set(Field::Title, "New"));
        CHECK(has_info(r.plan, "16 bytes behind its tag"));
        check_verified(w, r.plan);
    }
    {   // a secondary next to a front tag, rewritten by SyncExisting
        const Bytes front = id3_tag(300);
        Aiff w(cat({front, aiff({comm(), rb::id3(keep, true), ssnd()})}));
        const Result r = plan_for(w, set(Field::Title, "New"), ConfigValues(), front.size());
        CHECK(infos_about(r.plan) == 1);
        check_verified(w, r.plan);
    }
    {   // zero bytes are padding
        Aiff w(aiff({comm(), rb::id3(cat({tag, Bytes(8)}), true), ssnd()}));
        const Result r = plan_for(w, set(Field::Title, "New"));
        CHECK(infos_about(r.plan) == 0);
        check_verified(w, r.plan);
    }
    {   // nothing behind the tag; a chunk that is not rewritten loses nothing
        Aiff w(aiff({comm(), rb::id3(tag, true), ssnd()}));
        CHECK(infos_about(plan_for(w, set(Field::Title, "New")).plan) == 0);
        const Bytes front = id3_tag(300);
        Aiff left(cat({front, aiff({comm(), rb::id3(keep, true), ssnd()})}));
        const Result r = plan_for(left, set(Field::Title, "New"), keep_all(), front.size());
        CHECK(infos_about(r.plan) == 0);
        check_verified(left, r.plan);
    }
}

TEST_CASE("aiff plan: Leave and SyncExisting move nothing from another tag (E1 is Remove only)", "[aiffplan][id3]") {
    const Bytes v1 = v1_with_title("v1 title");
    Aiff w(cat({aiff({comm(), rb::id3(frames_tag({{"TPE1", "a"}}), true), ssnd()}), v1}));
    for (const ConfigValues& c : {keep_all(), ConfigValues()}) {
        const Result r = plan_for(w, set(Field::Album, "L"), c);
        Aiff back(r.file);
        CHECK(field_of(back.id3_tag(), Field::Title) == "<none>");
        CHECK(field_of(r.file, Field::Title) == "v1 title");
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: a Comment written into a COMT behind an ANNO run reads back when the runs are apart by an empty JUNK (C1)", "[aiffplan]") {
    Aiff w(aiff({comm(), anno("abcd"), junk(0), rb::comt({{7, 0, "c"}}), ssnd()}));
    const EditSet e = set(Field::Comment, "abcdefghijkl");
    const Result r = plan_for(w, e);
    REQUIRE(ids(r.form) == "COMM|ANNO|JUNK|COMT|JUNK|SSND");
    CHECK(r.form.size == r.file.size() - 8);
    CHECK(chunk_text(r, "ANNO") == "abcd");
    CHECK(first_comment(r).text == "abcdefghijkl");
    CHECK(field_of(r.file, Field::Comment) == "abcdefghijkl");
    check_verified(w, r.plan);
    check_second_save_changes_nothing(r, e);
}

TEST_CASE("aiff plan: dropping a further NAME between two runs leaves the Comment as it read (C1)", "[aiffplan]") {
    Aiff w(aiff({comm(), anno("abcd"), name("One"), name("Two"), rb::comt({{7, 0, "c"}}), ssnd()}));
    REQUIRE(field_of(w.bytes(), Field::Comment) == "c");
    const EditSet e = set(Field::Title, "New");
    const Result r = plan_for(w, e);
    REQUIRE(ids(r.form) == "COMM|ANNO|NAME|COMT|SSND");   // one run now
    CHECK(r.form.size == r.file.size() - 8);
    CHECK(chunk_text(r, "ANNO") == "abcd");
    CHECK(chunk_text(r, "NAME") == "New");
    CHECK(field_of(r.file, Field::Comment) == "c");
    CHECK(field_of(r.file, Field::Title) == "New");
    check_verified(w, r.plan);
    check_second_save_changes_nothing(r, e);
}

TEST_CASE("aiff plan: a Title that uses up the JUNK between two runs leaves the Comment as it read (C1)", "[aiffplan]") {
    Aiff w(aiff({comm(), anno("abcd"), junk(4), rb::comt({{7, 0, "c"}}), ssnd()}));
    REQUIRE(field_of(w.bytes(), Field::Comment) == "c");
    const EditSet e = set(Field::Title, "New");
    const Result r = plan_for(w, e);
    // step 6d (owner decision N6 of 2026-11-14, the one allowed edit of a field-path test that pins a join): the new NAME fills the window exactly and would
    // stand directly in front of COMT, so the runs are kept apart: a rebuild, the window keeps its in-place layout, an empty JUNK between the two runs.  Before
    // 6d this was InPlace and "COMM|ANNO|NAME|COMT|SSND" (one run).
    CHECK(r.plan.mode == PlanMode::Rebuild);
    REQUIRE(ids(r.form) == "COMM|ANNO|NAME|JUNK|COMT|SSND");   // two runs
    CHECK(chunk_text(r, "ANNO") == "abcd");
    CHECK(field_of(r.file, Field::Comment) == "c");
    CHECK(field_of(r.file, Field::Title) == "New");
    check_verified(w, r.plan);
    check_second_save_changes_nothing(r, e);
}

TEST_CASE("aiff plan: P1 and R2 carry the Comment the reader shows, the COMT of a later run (C1)", "[aiffplan]") {
    {   // P1: a new ID3 chunk
        Aiff w(aiff({comm(), anno("a"), ssnd(), rb::comt({{7, 0, "c"}})}));
        const Result r = plan_for(w, set(Field::Album, "L"));
        Aiff back(r.file);
        CHECK(field_of(back.id3_tag(), Field::Comment) == "c");
        CHECK(field_of(r.file, Field::Comment) == "c");
        check_verified(w, r.plan);
    }
    {   // R2: an existing ID3 chunk
        Aiff w(aiff({comm(), anno("a"), ssnd(), rb::comt({{7, 0, "c"}}), rb::id3(id3_tag(400), true)}));
        const Result r = plan_for(w, set(Field::Album, "L"), drop_secondaries());
        Aiff back(r.file);
        CHECK(back.text_tag() == nullptr);
        CHECK(field_of(back.id3_tag(), Field::Comment) == "c");
        check_verified(w, r.plan);
    }
    {   // R2: a front tag
        const Bytes tag = id3_tag(1000);
        Aiff w(cat({tag, aiff({comm(), anno("a"), ssnd(), rb::comt({{7, 0, "c"}})})}));
        const Result r = plan_for(w, set(Field::Album, "L"), drop_secondaries(), tag.size());
        Aiff back(r.file);
        CHECK(field_of(front_of(back), Field::Comment) == "c");
        check_verified(w, r.plan);
    }
    {   // without a COMT: the first non-empty ANNO, as the reader shows it
        Aiff w(aiff({comm(), anno(""), anno("b"), ssnd()}));
        REQUIRE(field_of(w.bytes(), Field::Comment) == "b");
        const Result r = plan_for(w, set(Field::Album, "L"));
        Aiff back(r.file);
        CHECK(field_of(back.id3_tag(), Field::Comment) == "b");
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: removing the Comment removes every comment and every ANNO; MARK stays; the field reads empty (A7)", "[aiffplan]") {
    Aiff w(aiff({comm(), rb::comt({{7, 3, "m"}}), anno("a"), rb::Chunk{"MARK", Bytes(2), {}}, anno("b"), ssnd()}));
    const Result r = plan_for(w, removal(Field::Comment));
    CHECK(r.plan.mode == PlanMode::Rebuild);
    REQUIRE(ids(r.form) == "COMM|MARK|SSND");
    CHECK(r.form.size == r.file.size() - 8);
    CHECK(field_of(r.file, Field::Comment) == "<none>");
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: removing the last chunk of a run removes the run, the JUNK behind it stays (P2)", "[aiffplan]") {
    Aiff w(aiff({comm(), name("T"), junk(16), ssnd()}));
    const Result r = plan_for(w, removal(Field::Title));
    CHECK(r.plan.mode == PlanMode::Rebuild);
    REQUIRE(ids(r.form) == "COMM|JUNK|SSND");
    CHECK(must_find(r.form, "JUNK").size == 16);
    CHECK(r.form.size == r.file.size() - 8);
    bool removed = false;
    for (const Step& s : r.plan.steps) removed = removed || s.kind == StepKind::Removed;
    CHECK(removed);
    Aiff back(r.file);
    CHECK(back.text_tag() == nullptr);
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
    // a run with a chunk left is rewritten: NAME and AUTH have 10 bytes each, the rest of 10 bytes is a JUNK with 2
    Aiff two(aiff({comm(), name("T"), auth("A"), ssnd()}));
    const Result s = plan_for(two, removal(Field::Title));
    CHECK(s.plan.mode == PlanMode::InPlace);
    REQUIRE(ids(s.form) == "COMM|AUTH|JUNK|SSND");
    CHECK(must_find(s.form, "JUNK").size == 2);
    check_verified(two, s.plan);
}

TEST_CASE("aiff plan: an edit drops a further NAME with an info; AUTH stays (A8)", "[aiffplan]") {
    Aiff w(aiff({comm(), name("One"), name("Two"), auth("A"), ssnd()}));
    {
        const Result r = plan_for(w, set(Field::Title, "New"));
        CHECK(r.plan.mode == PlanMode::Rebuild);
        REQUIRE(ids(r.form) == "COMM|NAME|AUTH|SSND");
        CHECK(chunk_text(r, "NAME") == "New");
        CHECK(chunk_text(r, "AUTH") == "A");
        CHECK(field_of(r.file, Field::Title) == "New");
        CHECK(has_info(r.plan, "NAME"));
        CHECK(r.form.size == r.file.size() - 8);
        CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
        check_verified(w, r.plan);
    }
    {   // removing Title instead: no NAME left, the field reads empty
        const Result r = plan_for(w, removal(Field::Title));
        REQUIRE(ids(r.form) == "COMM|AUTH|SSND");
        CHECK(find(r.form, "NAME") == nullptr);
        CHECK(field_of(r.file, Field::Title) == "<none>");
        CHECK(has_info(r.plan, "NAME"));
        CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: an edit of the Comment drops a further COMT (A13)", "[aiffplan]") {
    Aiff w(aiff({comm(), rb::comt({{1, 0, "first"}}), rb::comt({{2, 0, "second"}}), ssnd()}));
    {
        const Result r = plan_for(w, set(Field::Comment, "fresh"));
        REQUIRE(ids(r.form) == "COMM|COMT|SSND");
        CHECK(first_comment(r).text == "fresh");
        CHECK(first_comment(r).time_stamp == 1);
        CHECK(field_of(r.file, Field::Comment) == "fresh");
        CHECK(has_info(r.plan, "COMT"));
        CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
        check_verified(w, r.plan);
    }
    {
        const Result r = plan_for(w, removal(Field::Comment));
        REQUIRE(ids(r.form) == "COMM|SSND");
        CHECK(field_of(r.file, Field::Comment) == "<none>");
        CHECK(has_info(r.plan, "COMT"));
        CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: a further NAME stays when Title is not edited", "[aiffplan]") {
    Aiff w(aiff({comm(), name("One"), name("Two"), ssnd()}));
    const Result r = plan_for(w, set(Field::Artist, "A"));
    REQUIRE(ids(r.form) == "COMM|NAME|AUTH|JUNK|NAME|SSND");
    CHECK(as_text(payload(r.file, r.form.chunks[1])) == "One");
    CHECK(as_text(payload(r.file, r.form.chunks[4])) == "Two");
    CHECK(field_of(r.file, Field::Title) == "One");
    CHECK(field_of(r.file, Field::Artist) == "A");
    CHECK_FALSE(has_info(r.plan, "NAME"));
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: chunks of several runs - each is its own window", "[aiffplan]") {
    {
        Aiff w(aiff({comm(), name("T"), ssnd(), auth("A")}));
        EditSet e;
        e.set(Field::Title, "U");
        e.set(Field::Artist, "B");
        const Result r = plan_for(w, e);
        CHECK(r.plan.mode == PlanMode::InPlace);
        REQUIRE(ids(r.form) == "COMM|NAME|SSND|AUTH");
        CHECK(chunk_text(r, "NAME") == "U");
        CHECK(chunk_text(r, "AUTH") == "B");
        CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
        check_verified(w, r.plan);
    }
    {   // an unknown chunk between two runs stays
        const Bytes unknown = filled(6, 9);
        Aiff w(aiff({comm(), name("T"), rb::Chunk{"XYZW", unknown, {}}, auth("A"), ssnd()}));
        EditSet e;
        e.set(Field::Title, "Title");
        e.set(Field::Artist, "Artist");
        const Result r = plan_for(w, e, with_int(AG4_OPT_PADDING_RIFF, 0));
        REQUIRE(ids(r.form) == "COMM|NAME|XYZW|AUTH|SSND");
        CHECK(chunk_text(r, "NAME") == "Title");
        CHECK(chunk_text(r, "AUTH") == "Artist");
        CHECK(payload(r.file, must_find(r.form, "XYZW")) == unknown);
        CHECK(r.form.size == r.file.size() - 8);
        CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: a field missing from the text is appended to the first run", "[aiffplan]") {
    Aiff w(aiff({comm(), name("T"), ssnd(), auth("A")}));
    const Result r = plan_for(w, set(Field::Copyright, "C"));
    REQUIRE(ids(r.form) == "COMM|NAME|(c) |JUNK|SSND|AUTH");
    CHECK(chunk_text(r, "(c) ") == "C");
    CHECK(field_of(r.file, Field::Copyright) == "C");
    CHECK(chunk_text(r, "AUTH") == "A");
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: unknown chunks, MARK, INST, APPL are copied byte for byte (A3)", "[aiffplan]") {
    const Bytes inst = filled(20, 2), appl = filled(9, 3), xyzw = filled(7, 4);
    Aiff w(aiff({comm(), rb::Chunk{"MARK", Bytes(2), {}}, name("T"), rb::Chunk{"INST", inst, {}}, rb::Chunk{"APPL", appl, {}}, rb::Chunk{"XYZW", xyzw, {}}, ssnd()}));
    const Result r = plan_for(w, set(Field::Comment, std::string(500, 'c')));
    CHECK(r.plan.mode == PlanMode::Rebuild);
    REQUIRE(ids(r.form) == "COMM|MARK|NAME|ANNO|JUNK|INST|APPL|XYZW|SSND");
    CHECK(payload(r.file, must_find(r.form, "MARK")) == Bytes(2));
    CHECK(payload(r.file, must_find(r.form, "INST")) == inst);
    CHECK(payload(r.file, must_find(r.form, "APPL")) == appl);
    CHECK(payload(r.file, must_find(r.form, "XYZW")) == xyzw);
    CHECK(r.form.size == r.file.size() - 8);
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: a line break is written as it is (O4)", "[aiffplan]") {
    Aiff w(aiff({comm(), name("Old"), junk(100), ssnd()}));
    const Result r = plan_for(w, set(Field::Title, "line one\nline two\r\nend"));
    CHECK(chunk_text(r, "NAME") == "line one\nline two\r\nend");
    CHECK(field_of(r.file, Field::Title) == "line one\nline two\r\nend");
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

// ---- ID3 and the policies

TEST_CASE("aiff plan: an ID3 chunk is the primary, the text follows SecondaryTags (SyncExisting, Leave, Remove with R2)", "[aiffplan][id3]") {
    Aiff w(aiff({comm(), name("Old"), ssnd(), rb::id3(id3_tag(100), true)}));
    {
        const Result r = plan_for(w, set(Field::Title, "New"));
        CHECK(r.plan.mode == PlanMode::InPlace);
        CHECK(r.file.size() == w.bytes().size());
        CHECK(chunk_text(r, "NAME") == "New");
        Aiff back(r.file);
        CHECK(text_of(back.id3_tag(), "TIT2") == "New");
        CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
        check_verified(w, r.plan);
    }
    {
        const Result r = plan_for(w, set(Field::Title, "New"), keep_all());
        CHECK(r.plan.mode == PlanMode::InPlace);
        CHECK(chunk_text(r, "NAME") == "Old");
        Aiff back(r.file);
        CHECK(text_of(back.id3_tag(), "TIT2") == "New");
        check_verified(w, r.plan);
    }
    {
        const Result r = plan_for(w, set(Field::Title, "New"), drop_secondaries());
        CHECK(r.plan.mode == PlanMode::Rebuild);
        REQUIRE(ids(r.form) == "COMM|SSND|ID3 ");
        CHECK(r.form.size == r.file.size() - 8);
        bool removed = false;
        for (const Step& s : r.plan.steps) removed = removed || (s.kind == StepKind::Removed && s.reason == "SecondaryTagPolicy::Remove");
        CHECK(removed);
        CHECK(field_of(r.file, Field::Title) == "New");
        CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
        check_verified(w, r.plan);
    }
    {   // R2: what only the text holds moves into the tag; what the tag holds is not overwritten; an edited field does not come back
        Aiff two(aiff({comm(), name("Text title"), auth("Art"), rb::comt({{1, 0, "note"}}), ssnd(), rb::id3(id3_tag(400), true)}));
        const Result r = plan_for(two, set(Field::Album, "L"), drop_secondaries());
        REQUIRE(ids(r.form) == "COMM|SSND|ID3 ");
        Aiff back(r.file);
        CHECK(field_of(back.id3_tag(), Field::Title) == "Old");
        CHECK(field_of(back.id3_tag(), Field::Artist) == "Art");
        CHECK(field_of(back.id3_tag(), Field::Comment) == "note");
        CHECK(field_of(back.id3_tag(), Field::Album) == "L");
        check_verified(two, r.plan);
        const Result gone = plan_for(two, removal(Field::Artist), drop_secondaries());
        CHECK(field_of(gone.file, Field::Artist) == "<none>");
        check_verified(two, gone.plan);
        // Leave and SyncExisting move nothing
        const Result left = plan_for(two, set(Field::Album, "L"), keep_all());
        Aiff back_left(left.file);
        CHECK(field_of(back_left.id3_tag(), Field::Artist) == "<none>");
        check_verified(two, left.plan);
    }
}

TEST_CASE("aiff plan: id3 in lower case keeps its spelling", "[aiffplan][id3]") {
    Aiff w(aiff({comm(), ssnd(), rb::id3(id3_tag(100), false)}));
    {
        const Result r = plan_for(w, set(Field::Title, "New"));
        CHECK(r.plan.mode == PlanMode::InPlace);
        REQUIRE(ids(r.form) == "COMM|SSND|id3 ");
        check_verified(w, r.plan);
    }
    {
        const Result r = plan_for(w, set(Field::Lyrics, std::string(5000, 'l')));
        CHECK(r.plan.mode == PlanMode::Rebuild);
        REQUIRE(ids(r.form) == "COMM|SSND|id3 ");
        CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
        check_verified(w, r.plan);
    }
}

TEST_CASE("aiff plan: a secondary text with a value beyond ASCII keeps its chunk with a warning naming the field (A5)", "[aiffplan][id3]") {
    Aiff w(aiff({comm(), name("Old"), ssnd(), rb::id3(id3_tag(100), true)}));
    const Result r = plan_for(w, set(Field::Title, kMueller));
    CHECK(chunk_text(r, "NAME") == "Old");
    CHECK(has_warning(r.plan, "Title"));
    CHECK(field_of(r.file, Field::Title) == kMueller);
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
    // a comment above the limit of COMT, as secondary
    Aiff c(aiff({comm(), rb::comt({{7, 0, "old"}}), ssnd(), rb::id3(id3_tag(100), true)}));
    const Result s = plan_for(c, set(Field::Comment, std::string(65536, 'c')));
    CHECK(first_comment(s).text == "old");
    CHECK(has_warning(s.plan, "Comment"));
    check_verified(c, s.plan);
}

TEST_CASE("aiff plan: Remove drops every text chunk, also a further NAME, with an info (B2)", "[aiffplan][id3]") {
    Aiff w(aiff({comm(), name("One"), name("Two"), ssnd(), rb::id3(id3_tag(100), true)}));
    const Result r = plan_for(w, set(Field::Album, "L"), drop_secondaries());
    REQUIRE(ids(r.form) == "COMM|SSND|ID3 ");
    CHECK(find(r.form, "NAME") == nullptr);
    CHECK(field_of(r.file, Field::Title) == "Old");
    CHECK(has_info(r.plan, "NAME"));
    CHECK(r.form.size == r.file.size() - 8);
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: a second ID3 chunk is copied with an info", "[aiffplan][id3]") {
    const Bytes second = writecheck::id3v2_tag(100, "Second", "Second artist");
    Aiff w(aiff({comm(), rb::id3(id3_tag(100), true), ssnd(), rb::id3(second, true)}));
    const Result r = plan_for(w, set(Field::Title, "New"));
    REQUIRE(r.form.chunks.size() == 4);
    CHECK(payload(r.file, r.form.chunks[3]) == second);
    CHECK(has_info(r.plan, "second ID3"));
    CHECK(field_of(r.file, Field::Title) == "New");
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("aiff plan: a removal of a field a second ID3 chunk still holds gives a warning naming the field (C4)", "[aiffplan][id3]") {
    const Bytes second = writecheck::id3v2_tag(100, "Second", "Second artist");
    Aiff w(aiff({comm(), rb::id3(id3_tag(100), true), ssnd(), rb::id3(second, true)}));
    {   // the first chunk holds the Title too, the second one is what remains
        const Result r = plan_for(w, removal(Field::Title));
        CHECK(has_warning(r.plan, "second ID3 chunk still holds Title"));
        CHECK(has_info(r.plan, "second ID3"));
        REQUIRE(r.form.chunks.size() == 4);
        CHECK(payload(r.file, r.form.chunks[3]) == second);
        CHECK(field_of(r.file, Field::Title) == "Second");
        check_verified(w, r.plan);
    }
    {   // only the second chunk holds the Artist
        const Result r = plan_for(w, removal(Field::Artist));
        CHECK(has_warning(r.plan, "second ID3 chunk still holds Artist"));
        check_verified(w, r.plan);
    }
    {   // it does not hold the Album; a value that is set is no removal
        const Result r = plan_for(w, removal(Field::Album));
        CHECK_FALSE(has_warning(r.plan, "second ID3"));
        check_verified(w, r.plan);
        const Result s = plan_for(w, set(Field::Title, "New"));
        CHECK_FALSE(has_warning(s.plan, "second ID3"));
        check_verified(w, s.plan);
    }
    {   // with a front tag as the primary
        const Bytes tag = id3_tag(300);
        Aiff f(cat({tag, aiff({comm(), rb::id3(id3_tag(100), true), ssnd(), rb::id3(second, true)})}));
        const Result r = plan_for(f, removal(Field::Title), ConfigValues(), tag.size());
        CHECK(has_warning(r.plan, "second ID3 chunk still holds Title"));
        check_verified(f, r.plan);
    }
}

TEST_CASE("aiff plan: a second ID3 chunk without a readable tag is copied with the info too (C4)", "[aiffplan][id3]") {
    const Bytes garbage(40, std::byte{'z'});
    Aiff w(aiff({comm(), rb::id3(id3_tag(100), true), ssnd(), rb::id3(garbage, false)}));
    const Result r = plan_for(w, set(Field::Title, "New"));
    REQUIRE(ids(r.form) == "COMM|ID3 |SSND|id3 ");
    CHECK(payload(r.file, r.form.chunks[3]) == garbage);
    CHECK(has_info(r.plan, "second ID3"));
    CHECK(field_of(r.file, Field::Title) == "New");
    check_verified(w, r.plan);
    // one chunk: no such info
    Aiff one(aiff({comm(), rb::id3(id3_tag(100), true), ssnd()}));
    const Result s = plan_for(one, set(Field::Title, "New"));
    CHECK_FALSE(has_info(s.plan, "second ID3"));
    check_verified(one, s.plan);
    // the first chunk is no second one: a removal from it alone gives no warning
    const Result gone = plan_for(one, removal(Field::Title));
    CHECK_FALSE(has_warning(gone.plan, "second ID3"));
    check_verified(one, gone.plan);
}

TEST_CASE("aiff plan: a removal that Leave keeps because the text is secondary to a new ID3 chunk gives a warning naming the field (C5)", "[aiffplan][id3]") {
    Aiff w(aiff({comm(), name("Old"), ssnd()}));
    EditSet e;
    e.set(Field::Album, "L");
    e.remove(Field::Title);
    {
        const Result r = plan_for(w, e, keep_all());
        REQUIRE(ids(r.form) == "COMM|NAME|ID3 |SSND");
        CHECK(chunk_text(r, "NAME") == "Old");
        CHECK(has_warning(r.plan, "text chunk still holds Title"));
        CHECK(field_of(r.file, Field::Title) == "Old");
        check_verified(w, r.plan);
    }
    {   // SyncExisting removes it: no warning
        const Result r = plan_for(w, e);
        CHECK(find(r.form, "NAME") == nullptr);
        CHECK_FALSE(has_warning(r.plan, "still holds"));
        CHECK(field_of(r.file, Field::Title) == "<none>");
        check_verified(w, r.plan);
    }
    {   // a field the text does not hold: nothing is kept
        EditSet other;
        other.set(Field::Album, "L");
        other.remove(Field::Artist);
        const Result r = plan_for(w, other, keep_all());
        CHECK_FALSE(has_warning(r.plan, "still holds"));
        check_verified(w, r.plan);
    }
    {   // the Comment in a later run
        Aiff c(aiff({comm(), name("Old"), ssnd(), rb::comt({{7, 0, "c"}})}));
        EditSet comment;
        comment.set(Field::Album, "L");
        comment.remove(Field::Comment);
        const Result r = plan_for(c, comment, keep_all());
        CHECK(has_warning(r.plan, "text chunk still holds Comment"));
        CHECK(field_of(r.file, Field::Comment) == "c");
        check_verified(c, r.plan);
    }
}

TEST_CASE("aiff plan: an ID3 chunk in place within its room; else a rebuild with PaddingId3v2", "[aiffplan][id3]") {
    for (const rb::Chunk& room : {junk(100), blank(100)}) {
        Aiff w(aiff({comm(), rb::id3(id3_tag(0), true), room, ssnd()}));
        const Result r = plan_for(w, set(Field::Comment, std::string(30, 'c')));
        CHECK(r.plan.mode == PlanMode::InPlace);
        CHECK(r.file.size() == w.bytes().size());
        REQUIRE(ids(r.form) == "COMM|ID3 |SSND");   // the room is taken into the tag
        CHECK(field_of(r.file, Field::Comment) == std::string(30, 'c'));
        CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
        check_verified(w, r.plan);

        const Result big = plan_for(w, set(Field::Lyrics, std::string(5000, 'l')), with_int(AG4_OPT_PADDING_ID3V2, 300));
        CHECK(big.plan.mode == PlanMode::Rebuild);
        REQUIRE(big.plan.patches.size() == 1);
        CHECK(big.form.size == big.file.size() - 8);
        REQUIRE(ids(big.form) == "COMM|ID3 |SSND");
        Aiff back(big.file);
        REQUIRE(back.id3_tag());
        CHECK(padding_of(back.id3_tag()) == 300);
        CHECK(back.id3_tag()->range.length == must_find(big.form, "ID3 ").size);
        CHECK(ssnd_of(big.file) == ssnd_of(w.bytes()));
        check_verified(w, big.plan);
    }
}

TEST_CASE("aiff plan: under InPlaceOnly the refusal names the ID3 chunk without its blank, in its spelling", "[aiffplan][id3]") {
    std::string message;
    Aiff upper(aiff({comm(), rb::id3(id3_tag(0), true), junk(8), ssnd()}));
    CHECK(plan_status(upper.bytes(), set(Field::Lyrics, std::string(5000, 'l')), in_place_only(), &message) == AG4_UNSUPPORTED);
    CHECK(message.find("the ID3 chunk and the room behind it have") != std::string::npos);
    CHECK(message.find("JUNK") == std::string::npos);
    Aiff lower(aiff({comm(), rb::id3(id3_tag(0), false), ssnd()}));
    CHECK(plan_status(lower.bytes(), set(Field::Lyrics, std::string(5000, 'l')), in_place_only(), &message) == AG4_UNSUPPORTED);
    CHECK(message.find("the id3 chunk and the room behind it have") != std::string::npos);
    // an odd tag as the last chunk of the form, without a pad byte
    Aiff odd(without_last_pad(aiff({comm(), ssnd(), rb::id3(id3_tag(101), true)})));
    CHECK(plan_status(odd.bytes(), set(Field::Title, "New"), in_place_only(), &message) == AG4_UNSUPPORTED);
    CHECK(message.find("the ID3 chunk and the room behind it end on an odd byte") != std::string::npos);
}

TEST_CASE("aiff plan: an ID3 chunk without a readable tag is refused", "[aiffplan][id3]") {
    CHECK(plan_status(aiff({comm(), name("T"), rb::id3(Bytes(40, std::byte{'z'}), true), ssnd()}), set(Field::Title, "x")) == AG4_UNSUPPORTED);
    Bytes tag = writecheck::id3v2_tag(246);
    tag.resize(40);   // the tag claims 246 bytes, the chunk holds 40
    std::string message;
    CHECK(plan_status(aiff({comm(), rb::id3(tag, false), ssnd()}), set(Field::Track, "1"), ConfigValues(), &message) == AG4_UNSUPPORTED);
    CHECK(message.find("the id3 chunk holds no readable") != std::string::npos);
}

TEST_CASE("aiff plan: removals only on a file whose only tag is an unreadable ID3 chunk are refused (C2)", "[aiffplan][id3]") {
    const Bytes original = aiff({comm(), rb::id3(Bytes(40, std::byte{'z'}), true), ssnd()});
    std::string message;
    CHECK(plan_status(original, removal(Field::Title), ConfigValues(), &message) == AG4_UNSUPPORTED);
    CHECK(message.find("the ID3 chunk holds no readable") != std::string::npos);
    CHECK(plan_status(original, removal(Field::Album)) == AG4_UNSUPPORTED);
    // nothing to do: the file is copied
    Aiff w(original);
    const Result none = plan_for(w, EditSet());
    CHECK(all_copies(none.plan));
    CHECK(none.file == original);
    check_verified(w, none.plan);
}

TEST_CASE("aiff plan: a model with an ID3 tag but no ID3 chunk in the form is an internal error", "[aiffplan][id3]") {
    Aiff plain(aiff({comm(), name("Old"), ssnd()}));
    Aiff with_chunk(aiff({comm(), rb::id3(id3_tag(100), true), ssnd()}));
    FileModel m = plain.model();
    m.tags.push_back(*with_chunk.id3_tag());
    const MemorySource src = plain.source();
    CHECK(status_of([&] { plan_aiff_save(m, src, set(Field::Title, "x"), ConfigValues()); }) == AG4_INTERNAL);
}

// ---- around the form (A11)

TEST_CASE("aiff plan: a front ID3v2 tag is the primary, nothing new is created (K1, K1a, K1c)", "[aiffplan][front]") {
    const Bytes tag = id3_tag(300);
    const Bytes form = aiff({comm(), ssnd()});
    Aiff w(cat({tag, form}));
    EditSet e;
    e.set(Field::Title, "New");
    e.set(Field::Track, "5");
    const Result r = plan_for(w, e, ConfigValues(), tag.size());
    CHECK(r.plan.mode == PlanMode::InPlace);
    CHECK(r.plan.patches.empty());
    CHECK(r.file.size() == w.bytes().size());
    CHECK(form_bytes(r.file, tag.size()) == form);
    Aiff back(r.file);
    CHECK(text_of(front_of(back), "TIT2") == "New");
    CHECK(text_of(front_of(back), "TRCK") == "5");
    CHECK(back.id3_tag() == nullptr);
    CHECK(back.text_tag() == nullptr);
    check_verified(w, r.plan);
    // AlwaysRebuild: the size of the form is patched to what it was
    const MemorySource src = w.source();
    const WritePlan forced = plan_aiff_save(w.model(), src, e, with_int(AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD));
    const Bytes forced_file = apply_plan(forced, w.bytes());
    CHECK(forced.mode == PlanMode::Rebuild);
    CHECK(form_bytes(forced_file, form_start(forced_file)) == form);
    check_verified(w, forced);
}

TEST_CASE("aiff plan: a front tag with text and an ID3 chunk - both secondaries", "[aiffplan][front]") {
    const Bytes tag = id3_tag(300);
    const Bytes form = aiff({comm(), name("Old"), ssnd(), rb::id3(id3_tag(100), true)});
    Aiff w(cat({tag, form}));
    const uint64_t at = tag.size();
    {
        const Result r = plan_for(w, set(Field::Title, "New"), ConfigValues(), at);
        CHECK(r.plan.mode == PlanMode::InPlace);
        CHECK(chunk_text(r, "NAME") == "New");
        Aiff back(r.file);
        CHECK(text_of(front_of(back), "TIT2") == "New");
        CHECK(text_of(back.id3_tag(), "TIT2") == "New");
        CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
        check_verified(w, r.plan);
    }
    {
        const Result r = plan_for(w, set(Field::Title, "New"), keep_all(), at);
        CHECK(form_bytes(r.file, at) == form);
        Aiff back(r.file);
        CHECK(text_of(front_of(back), "TIT2") == "New");
        CHECK(text_of(back.id3_tag(), "TIT2") == "Old");
        check_verified(w, r.plan);
    }
    {
        const Result r = plan_for(w, set(Field::Title, "New"), drop_secondaries(), at);
        CHECK(r.plan.mode == PlanMode::Rebuild);
        REQUIRE(ids(r.form) == "COMM|SSND");
        CHECK(r.form.size == r.file.size() - at - 8);
        Aiff back(r.file);
        CHECK(text_of(front_of(back), "TIT2") == "New");
        CHECK(back.id3_tag() == nullptr);
        CHECK(back.text_tag() == nullptr);
        CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
        check_verified(w, r.plan);
    }
    {   // R2 next to a front tag
        Aiff t(cat({tag, aiff({comm(), name("Text"), auth("Art"), ssnd()})}));
        const Result r = plan_for(t, set(Field::Album, "L"), drop_secondaries(), at);
        REQUIRE(ids(r.form) == "COMM|SSND");
        Aiff back(r.file);
        CHECK(text_of(front_of(back), "TIT2") == "Old");
        CHECK(text_of(front_of(back), "TPE1") == "Art");
        check_verified(t, r.plan);
    }
}

TEST_CASE("aiff plan: a front tag that does not fit - a rebuild; the form stays byte for byte (K1b)", "[aiffplan][front]") {
    const Bytes tag = id3_tag(10);
    const Bytes form = aiff({comm(), name("Old"), ssnd()});
    Aiff w(cat({tag, form}));
    const MemorySource src = w.source();
    const ConfigValues c = keep_all();
    const WritePlan plan = plan_aiff_save(w.model(), src, set(Field::Lyrics, std::string(2000, 'l')), c);
    const Bytes file = apply_plan(plan, w.bytes());
    CHECK(plan.mode == PlanMode::Rebuild);
    CHECK(plan.patches.empty());
    CHECK(form_bytes(file, form_start(file)) == form);
    CHECK(ssnd_of(file) == ssnd_of(w.bytes()));
    Aiff back(file);
    REQUIRE(front_of(back));
    CHECK(text_of(front_of(back), "TIT2") == "Old");
    check_verified(w, plan);
    CHECK(plan_status(w.bytes(), set(Field::Lyrics, std::string(2000, 'l')), in_place_only()) == AG4_UNSUPPORTED);
}

TEST_CASE("aiff plan: the ID3v1 tag behind the form follows SecondaryTags, Lyrics3 and APE are copied (K1d)", "[aiffplan][front]") {
    const Bytes v1 = writecheck::id3v1_tag("Old v1");
    const Bytes form = aiff({comm(), name("Old"), junk(100), ssnd()});
    Aiff w(cat({form, v1}));
    {
        const Result r = plan_for(w, set(Field::Title, "New"));
        CHECK(r.file.size() == w.bytes().size());
        CHECK(v1_title(r.file) == "New");
        check_verified(w, r.plan);
    }
    {
        const Result r = plan_for(w, set(Field::Title, "New"), keep_all());
        CHECK(slice(r.file, r.file.size() - 128, 128) == v1);
        check_verified(w, r.plan);
    }
    {
        const Result r = plan_for(w, set(Field::Title, "New"), drop_secondaries());
        Aiff back(r.file);
        CHECK(back.first(TagType::Id3v1) == nullptr);
        CHECK(field_of(r.file, Field::Album) == "Old album");   // E1: what the tag alone held reads on, so the file need not shrink
        CHECK(r.file.size() == r.form.size + 8);                // but nothing is left behind the form
        check_verified(w, r.plan);
    }
    {   // a tag whose one value the edit replaces: nothing moves, and the file ends 128 bytes earlier
        Bytes only = writecheck::id3v1_tag("Old v1", "", 0, 255);
        std::fill(only.begin() + 63, only.begin() + 125, std::byte{0});
        Aiff t(cat({form, only}));
        const Result r = plan_for(t, set(Field::Title, "New"), drop_secondaries());
        CHECK(r.file.size() + 128 == t.bytes().size());
        CHECK(r.file.size() == form.size());
        CHECK(field_of(r.file, Field::Title) == "New");
        check_verified(t, r.plan);
    }
    {   // removals on a file without tags in the form still reach the ID3v1 tag
        Aiff bare(cat({aiff({comm(), ssnd()}), v1}));
        const Result r = plan_for(bare, removal(Field::Title));
        CHECK(v1_title(r.file).empty());
        CHECK_FALSE(has_info(r.plan, "nothing to remove"));
        check_verified(bare, r.plan);
    }
    {   // Lyrics3 in front of the ID3v1 tag: copied with an info
        const Bytes lyrics = lyrics3v2();
        Aiff l(cat({form, lyrics, v1}));
        const Result r = plan_for(l, set(Field::Title, "New"));
        CHECK(v1_title(r.file) == "New");
        CHECK(slice(r.file, r.file.size() - 128 - lyrics.size(), lyrics.size()) == lyrics);
        CHECK(has_info(r.plan, "Lyrics3"));
        check_verified(l, r.plan);
    }
    {   // APE behind the form: copied with an info
        const Bytes ape = writecheck::ape_tag("Title", "Old ape");
        Aiff a(cat({form, ape}));
        const Result r = plan_for(a, set(Field::Title, "New"));
        CHECK(slice(r.file, r.file.size() - ape.size(), ape.size()) == ape);
        CHECK(has_info(r.plan, "APE"));
        check_verified(a, r.plan);
    }
}

TEST_CASE("aiff plan: the FORM size does not count the tags around it", "[aiffplan][front]") {
    const Bytes tag = id3_tag(1000), v1 = writecheck::id3v1_tag();
    Aiff w(cat({tag, aiff({comm(), name("Old"), ssnd()}), v1}));
    // the front tag keeps its length; the Copyright, which the ID3v1 tag lacks, makes the text chunks grow
    const Result r = plan_for(w, set(Field::Copyright, std::string(200, 'c')), ConfigValues(), tag.size());
    CHECK(r.plan.mode == PlanMode::Rebuild);
    REQUIRE(r.plan.patches.size() == 1);
    REQUIRE(ids(r.form) == "COMM|NAME|(c) |JUNK|SSND");
    CHECK(r.form.size == r.file.size() - tag.size() - 128 - 8);
    CHECK(slice(r.file, r.file.size() - 128, 128) == v1);
    CHECK(ssnd_of(r.file) == ssnd_of(w.bytes()));
    check_verified(w, r.plan);
}

// ---- refusals (spec 4.6)

TEST_CASE("aiff plan: the form past the end of the file is refused", "[aiffplan][refuse]") {
    const Bytes plain = aiff({comm(), ssnd()});
    const Bytes past = rb::file(rb::Form::Aiff, {comm(), ssnd()}, static_cast<uint32_t>(plain.size() - 8 + 100));
    CHECK(plan_status(past, set(Field::Title, "x")) == AG4_UNSUPPORTED);
    CHECK(plan_status(past, EditSet()) == AG4_UNSUPPORTED);   // before the empty edit set is looked at
    CHECK(plan_status(cat({id3_tag(100), past}), set(Field::Title, "x")) == AG4_UNSUPPORTED);
}

TEST_CASE("aiff plan: a chunk past the end of the form is refused", "[aiffplan][refuse]") {
    rb::Chunk long_ssnd = ssnd();
    long_ssnd.declared_size = long_ssnd.payload.size() + 100;
    CHECK(plan_status(aiff({comm(), long_ssnd}), set(Field::Title, "x")) == AG4_UNSUPPORTED);
}

TEST_CASE("aiff plan: bytes that are no chunks are refused", "[aiffplan][refuse]") {
    Bytes ragged = aiff({comm(), ssnd()});
    for (int i = 0; i < 9; ++i) ragged.push_back(i == 0 ? std::byte{1} : std::byte{'a'});   // an ID with a control byte, counted in the form size
    const uint64_t size = ragged.size() - 8;
    for (size_t i = 0; i < 4; ++i) ragged[4 + i] = static_cast<std::byte>((size >> (8 * (3 - i))) & 0xFF);
    CHECK(plan_status(ragged, set(Field::Title, "x")) == AG4_UNSUPPORTED);
    CHECK(plan_status(ragged, EditSet()) == AG4_UNSUPPORTED);
}

TEST_CASE("aiff plan: a damaged COMT that would be rewritten is refused; copied when it is not touched", "[aiffplan][refuse]") {
    rb::Chunk bad = rb::comt({{7, 0, "x"}});
    bad.payload[1] = std::byte{2};   // it declares two comments and holds one
    {   // the COMT in its own run: Title goes elsewhere, the damaged chunk is copied
        const Bytes original = aiff({comm(), name("T"), ssnd(), bad});
        Aiff w(original);
        const Result r = plan_for(w, set(Field::Title, "U"));
        CHECK(payload(r.file, must_find(r.form, "COMT")) == bad.payload);
        CHECK(chunk_text(r, "NAME") == "U");
        check_verified(w, r.plan);
        CHECK(plan_status(original, set(Field::Comment, "new")) == AG4_UNSUPPORTED);
        CHECK(plan_status(original, removal(Field::Comment)) == AG4_UNSUPPORTED);
    }
    {   // the same run: a Title rewrites the run
        const Bytes original = aiff({comm(), name("T"), bad, ssnd()});
        CHECK(plan_status(original, set(Field::Title, "U")) == AG4_UNSUPPORTED);
        // Remove would drop the damaged run too
        CHECK(plan_status(aiff({comm(), bad, ssnd(), rb::id3(id3_tag(100), true)}), set(Field::Title, "U"), drop_secondaries()) == AG4_UNSUPPORTED);
    }
    {   // a first comment that runs past the chunk
        rb::Chunk cut = rb::comt({{7, 0, "abcd"}});
        cut.payload[8] = std::byte{0x7F};
        CHECK(plan_status(aiff({comm(), cut, ssnd()}), set(Field::Comment, "new")) == AG4_UNSUPPORTED);
    }
}

TEST_CASE("aiff plan: a node in front of the form that is no tag is refused", "[aiffplan][refuse]") {
    // the reader only puts tags there, so the model is made by hand: the layout keeps the bytes, the node is no tag any more
    Aiff w(cat({id3_tag(256), aiff({comm(), ssnd()})}));
    FileModel odd = w.model();
    REQUIRE(odd.layout.children.size() == 2);
    odd.layout.children[0].name = "leading bytes";
    const MemorySource src = w.source();
    std::string message;
    CHECK(status_of([&] { plan_aiff_save(odd, src, set(Field::Title, "x"), ConfigValues()); }, &message) == AG4_UNSUPPORTED);
    CHECK(message.find("does not start the file") != std::string::npos);
    CHECK(status_of([&] { plan_aiff_save(odd, src, EditSet(), ConfigValues()); }) == AG4_UNSUPPORTED);
}

TEST_CASE("aiff plan: an unreadable front tag is refused", "[aiffplan][refuse]") {
    // the reader accepts every header the probe takes for a tag, so the model of an unreadable tag is made by hand: the layout keeps the node, the tag is gone
    Aiff w(cat({id3_tag(256), aiff({comm(), ssnd()})}));
    FileModel unreadable = w.model();
    unreadable.tags.erase(std::remove_if(unreadable.tags.begin(), unreadable.tags.end(), [](const TagInstance& t) { return t.position == TagPosition::Start; }), unreadable.tags.end());
    const MemorySource src = w.source();
    std::string message;
    CHECK(status_of([&] { plan_aiff_save(unreadable, src, set(Field::Title, "x"), ConfigValues()); }, &message) == AG4_UNSUPPORTED);
    CHECK(message.find("AIFF form") != std::string::npos);
    CHECK(status_of([&] { plan_aiff_save(unreadable, src, EditSet(), ConfigValues()); }) == AG4_UNSUPPORTED);
    // an ID3v2.2 tag with the compression flag is read as empty and refused by the serializer
    Bytes compressed = id3_tag(256);
    compressed[3] = std::byte{2};
    compressed[5] = std::byte{0x40};
    CHECK(plan_status(cat({compressed, aiff({comm(), ssnd()})}), set(Field::Title, "x")) == AG4_UNSUPPORTED);
}

namespace {

// A sparse AIFF file whose FORM size is `form_size`: the sound data run to the end of the form.
struct HugeAiff {
    Bytes head;
    rb::SparseSource src;
    FileModel model;
    explicit HugeAiff(uint64_t form_size) : head(make_head(form_size)), src(8 + form_size, {{0, head}}), model(read_aiff(src, ReaderOptions())) {}

    static Bytes make_head(uint64_t form_size) {
        // 4 (form type) + COMM 8 + 18 + NAME 8 + 4 + the SSND header 8; the payload starts with the 8 bytes of offset and blockSize
        rb::Chunk s{"SSND", Bytes(8), {}};
        s.declared_size = form_size - 50;
        return rb::file(rb::Form::Aiff, {comm(), name("Old"), s}, static_cast<uint32_t>(form_size));
    }
};

ag4_status verdict(const HugeAiff& h, const WritePlan& plan) {
    AudioRanges audio = h.model.audio_ranges;
    audio.exact = true;
    return status_of([&] { verify_plan(plan, h.model, audio, Limits()); });
}

}  // namespace

TEST_CASE("aiff plan: a form above 0xFFFFFFFF is refused by the verifier before a byte is written (A12)", "[aiffplan][refuse]") {
    const HugeAiff h(0xFFFFFFFFull - 12);
    const ConfigValues no_room = with_int(AG4_OPT_PADDING_RIFF, 0);
    {   // an ANNO of 8 + 4 bytes: the form size is exactly 0xFFFFFFFF
        const WritePlan plan = plan_aiff_save(h.model, h.src, set(Field::Comment, "abcd"), no_room);
        REQUIRE(plan.patches.size() == 1);
        CHECK(plan.patches[0].value == 0xFFFFFFFFull);
        CHECK(verdict(h, plan) == AG4_OK);
    }
    {   // two bytes more
        const WritePlan plan = plan_aiff_save(h.model, h.src, set(Field::Comment, "abcdef"), no_room);
        REQUIRE(plan.patches.size() == 1);
        CHECK(plan.patches[0].value == 0xFFFFFFFFull + 2);
        CHECK(verdict(h, plan) == AG4_LIMIT_EXCEEDED);
    }
}

// A tag of ID3v2.3 text frames (encoding 0) and COMM / USLT frames (encoding 0, a language, no description), in the order given.
static Bytes g2_tag(const std::vector<std::tuple<std::string, std::string, std::string>>& frames) {   // id, language, text
    Bytes body;
    for (const auto& [id, lang, text] : frames) {
        Bytes data = ib::b({0});
        if (id == "COMM" || id == "USLT") {
            ib::put(data, ib::text(lang));
            data.push_back(std::byte{0});
        }
        ib::put(data, ib::text(text));
        ib::put(body, ib::frame(id, data, 0, 3));
    }
    return ib::tag_bytes(3, 0, body, 400);
}

TEST_CASE("aiff plan: \"\" on a field the primary holds in more frames gives one warning naming it, under every policy; the bytes of the serializer stay (G2)", "[aiffplan][id3]") {
    struct Case {
        Field field;
        const char* name;
        std::vector<std::tuple<std::string, std::string, std::string>> frames;
    };
    const Case cases[] = {
        {Field::Title, "Title", {{"TIT2", "", "First"}, {"TIT2", "", "Second"}}},
        {Field::Comment, "Comment", {{"COMM", "eng", "Main"}, {"COMM", "deu", "Other"}}},
        {Field::Lyrics, "Lyrics", {{"USLT", "eng", "Main"}, {"USLT", "deu", "Other"}}},
    };
    const ConfigValues policies[] = {ConfigValues(), keep_all(), drop_secondaries()};
    for (const Case& c : cases) {
        for (const ConfigValues& policy : policies) {
            for (const bool front : {false, true}) {
                CAPTURE(c.name, front);
                const Bytes tag = g2_tag(c.frames);
                Aiff w(front ? cat({tag, aiff({comm(), ssnd()})}) : aiff({comm(), rb::id3(tag, true), ssnd()}));
                const Result r = plan_for(w, set(c.field, ""), policy, front ? tag.size() : 0);
                Aiff back(r.file);
                CHECK(field_values(back.model(), c.field) == std::vector<std::string>{c.field == Field::Title ? "Second" : "Other"});
                CHECK(warnings_about(r.plan, c.name) == 1);
                CHECK(has_warning(r.plan, "holds another frame of"));
                check_verified(w, r.plan);
            }
        }
    }
    {   // the bytes of the frames are those the serializer wrote before: the first TIT2 empty, the second as it was
        const Bytes tag = g2_tag({{"TIT2", "", "First"}, {"TIT2", "", "Second"}});
        Aiff w(aiff({comm(), rb::id3(tag, true), ssnd()}));
        const Result r = plan_for(w, set(Field::Title, ""));
        Bytes expected;
        ib::put(expected, ib::frame("TIT2", ib::b({1, 0xFF, 0xFE}), 0, 3));
        Bytes second = ib::b({0});
        ib::put(second, ib::text("Second"));
        ib::put(expected, ib::frame("TIT2", second, 0, 3));
        CHECK(std::search(r.file.begin(), r.file.end(), expected.begin(), expected.end()) != r.file.end());
    }
    {   // one frame, or a removal: no such warning
        Aiff w(aiff({comm(), rb::id3(g2_tag({{"TIT2", "", "Only"}}), true), ssnd()}));
        const Result r = plan_for(w, set(Field::Title, ""));
        CHECK(field_of(r.file, Field::Title) == "<none>");
        CHECK(warnings_about(r.plan, "Title") == 0);
        Aiff two(aiff({comm(), rb::id3(g2_tag({{"TIT2", "", "A"}, {"TIT2", "", "B"}}), true), ssnd()}));
        const Result removed = plan_for(two, removal(Field::Title));
        CHECK(field_of(removed.file, Field::Title) == "<none>");
        CHECK(warnings_about(removed.plan, "Title") == 0);
    }
}

TEST_CASE("aiff plan: a new ID3 chunk that would hold no frame is not created (M-b)", "[aiffplan][id3]") {
    // an ID3v1 tag whose only value is the Album "\x80uro", which reads as a euro sign that ISO-8859-1 cannot hold
    Bytes v1 = writecheck::id3v1_tag("", "", 0, 255);
    std::fill(v1.begin() + 63, v1.begin() + 125, std::byte{0});
    const std::string album = "\x80uro";
    for (size_t i = 0; i < album.size(); ++i) v1[63 + i] = static_cast<std::byte>(album[i]);
    ConfigValues c = drop_secondaries();
    c.assign_int(AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_LATIN1);
    c.validate();
    const Bytes plain = aiff({comm(), ssnd()});
    Aiff w(cat({plain, v1}));
    REQUIRE(field_of(w.bytes(), Field::Album) == "\xE2\x82\xAC" "uro");
    const Result r = plan_for(w, removal(Field::Title), c);
    CHECK(find(r.form, "ID3 ") == nullptr);
    CHECK(find(r.form, "id3 ") == nullptr);
    CHECK(r.file.size() <= w.bytes().size());   // no 4 KiB of header and padding for nothing
    CHECK(warnings_about(r.plan, "Album") == 1);   // F2 stays
    CHECK(field_of(r.file, Field::Album) == "<none>");   // the ID3v1 tag is dropped by Remove and the Latin-1 frame cannot hold the value: it is lost, with the warning
    check_verified(w, r.plan);
}
