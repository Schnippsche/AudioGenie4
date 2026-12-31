// SPDX-License-Identifier: LGPL-2.1-or-later
// M4 WAV Tasks 5 and 6: the WAV planner with INFO as the primary tag, the id3 chunk and the secondary INFO list.  The new file is the plan applied to the original, parsed by the fixture's own parser.
#include "catch2/catch_amalgamated.hpp"

#include "config/values.hpp"
#include "session/edit_set.hpp"
#include "tags/fields.hpp"
#include "support/wav_write_checks.hpp"
#include "write/verify_plan.hpp"
#include "write/wav_plan.hpp"

#include <algorithm>
#include <tuple>

using namespace ag4;
using namespace wavwrite;
using writecheck::all_copies;
using writecheck::status_of;

namespace {

Bytes b(const std::string& s) {
    Bytes out;
    for (char c : s) out.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    return out;
}
rb::Chunk zstr(const std::string& id, const std::string& v) { return rb::Chunk{id, b(v + std::string(1, '\0')), {}}; }
rb::Chunk junk(size_t n) { return rb::Chunk{"JUNK", Bytes(n), {}}; }
rb::Chunk data(size_t n = 400) {
    Bytes d(n);
    for (size_t i = 0; i < n; ++i) d[i] = static_cast<std::byte>(i * 7 + 3);
    return rb::Chunk{"data", d, {}};
}
Bytes wav(std::vector<rb::Chunk> chunks, rb::Form form = rb::Form::Riff) { return rb::file(form, chunks); }

EditSet set(Field f, const std::string& v) {
    EditSet e;
    e.set(f, v);
    return e;
}

EditSet removal_of(Field f) {
    EditSet e;
    e.remove(f);
    return e;
}

struct Result {
    WritePlan plan;
    Bytes file;
    Form form;
};

Result plan_for(const Wav& w, const EditSet& e, const ConfigValues& c = ConfigValues()) {
    const MemorySource src = w.source();
    Result r;
    r.plan = plan_wav_save(w.model(), src, e, c);
    r.file = apply_plan(r.plan, w.bytes());
    r.form = parse_form(r.file);
    return r;
}

ConfigValues with_int(int32_t option, int64_t v) {
    ConfigValues c;
    c.assign_int(option, v);
    c.validate();
    return c;
}

void check_verified(const Wav& w, const WritePlan& plan) {
    AudioRanges audio = w.model().audio_ranges;
    audio.exact = true;
    verify_plan(plan, w.model(), audio, Limits());
}

Bytes data_of(const Bytes& file) { return payload(file, *find(parse_form(file), "data")); }

ag4_status plan_status(const Bytes& file, const EditSet& e, const ConfigValues& c = ConfigValues()) {
    Wav w(file);
    const MemorySource src = w.source();
    return status_of([&] { plan_wav_save(w.model(), src, e, c); });
}

}  // namespace

TEST_CASE("wav plan: a title that fits the INFO list and the JUNK behind it goes in place; the rest stays a JUNK chunk", "[wavplan]") {
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), junk(100), data()}));
    const Result r = plan_for(w, set(Field::Title, "A longer title"));
    CHECK(r.plan.mode == PlanMode::InPlace);
    CHECK(r.plan.patches.empty());
    CHECK(r.file.size() == w.bytes().size());
    REQUIRE(find(r.form, "JUNK"));
    CHECK(data_of(r.file) == data_of(w.bytes()));
    check_verified(w, r.plan);
    Wav back(r.file);
    CHECK(back.info_tag()->items[0].texts[0] == "A longer title");
}

TEST_CASE("wav plan: a list that grows beyond its room is a rebuild with a JUNK of PaddingRiff behind it and the RIFF size patched", "[wavplan]") {
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), data()}));
    const Result r = plan_for(w, set(Field::Comment, std::string(3000, 'c')), with_int(AG4_OPT_PADDING_RIFF, 600));
    CHECK(r.plan.mode == PlanMode::Rebuild);
    REQUIRE(r.plan.patches.size() == 1);
    CHECK(r.form.size == r.file.size() - 8);
    const ParsedChunk* j = find(r.form, "JUNK");
    REQUIRE(j);
    CHECK(j->size == 600);
    CHECK(data_of(r.file) == data_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("wav plan: a rest of 1 to 7 bytes cannot be a JUNK chunk and is a rebuild; a rest above MaxPadding is a rebuild", "[wavplan]") {
    // INAM "Old title" (10 bytes payload) shrinks to "Old titl" (9 + pad = 10): same size, in place; to "Old" (4): rest 6 -> rebuild
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old title")}), data()}));
    CHECK(plan_for(w, set(Field::Title, "Old titl")).plan.mode == PlanMode::InPlace);
    CHECK(plan_for(w, set(Field::Title, "Old")).plan.mode == PlanMode::Rebuild);
    Wav big(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), junk(5000), data()}));
    ConfigValues c;
    for (const int32_t id : {AG4_OPT_PADDING_ID3V2, AG4_OPT_PADDING_MP4, AG4_OPT_PADDING_FLAC, AG4_OPT_PADDING_ASF, AG4_OPT_PADDING_OPUS_TAGS, AG4_OPT_PADDING_RIFF}) c.assign_int(id, 100);
    c.assign_int(AG4_OPT_MAX_PADDING, 1000);
    c.validate();
    CHECK(plan_for(big, set(Field::Title, "New"), c).plan.mode == PlanMode::Rebuild);
}

TEST_CASE("wav plan: a file without tags gets a new INFO list directly in front of the data (O1, O7); the RF64 placeholder stays first", "[wavplan]") {
    Wav w(wav({junk(28), rb::fmt_pcm(2, 44100, 16), data()}));
    const Result r = plan_for(w, set(Field::Title, "New"));
    CHECK(r.plan.mode == PlanMode::Rebuild);
    REQUIRE(r.form.chunks.size() == 5);   // JUNK(28) fmt LIST JUNK(PaddingRiff) data
    CHECK(r.form.chunks[0].id == "JUNK");
    CHECK(r.form.chunks[0].size == 28);
    CHECK(r.form.chunks[2].id == "LIST");
    CHECK(r.form.chunks[3].id == "JUNK");
    CHECK(r.form.chunks[3].size == 4096);
    CHECK(r.form.chunks[4].id == "data");
    CHECK(data_of(r.file) == data_of(w.bytes()));
    check_verified(w, r.plan);
}

TEST_CASE("wav plan: a new INFO list goes in front of a wavl list", "[wavplan]") {
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::fact(100), rb::list("wavl", {data(), rb::slnt(10)})}));
    const Result r = plan_for(w, set(Field::Title, "New"));
    REQUIRE(r.form.chunks.size() == 5);   // fmt fact LIST/INFO JUNK LIST/wavl
    CHECK(r.form.chunks[2].id == "LIST");
    CHECK(r.form.chunks[3].id == "JUNK");
    CHECK(r.form.chunks[4].id == "LIST");
    check_verified(w, r.plan);
    Wav back(r.file);
    REQUIRE(back.info_tag());
    CHECK(back.info_tag()->items[0].texts[0] == "New");
}

TEST_CASE("wav plan: a JUNK of 28 bytes that is not the first chunk is ordinary room", "[wavplan]") {
    // the placeholder rule applies to the first chunk only (S9): fmt, INFO(INAM "Old"), JUNK(28), data; a 20-character title goes in place into that JUNK
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), junk(28), data()}));
    const Result r = plan_for(w, set(Field::Title, std::string(20, 't')));
    CHECK(r.plan.mode == PlanMode::InPlace);
    check_verified(w, r.plan);
}

TEST_CASE("wav plan: RIFX sizes are big endian; RF64 and BW64 get the ds64 riffSize patched", "[wavplan]") {
    for (const rb::Form form : {rb::Form::Rifx, rb::Form::Rf64, rb::Form::Bw64}) {
        const bool big = form == rb::Form::Rifx;
        const bool sixty_four = !big;
        auto build = [&](uint64_t riff_size, std::optional<uint32_t> declared = {}) {
            std::vector<rb::Chunk> chunks;
            if (sixty_four) chunks.push_back(rb::ds64(riff_size, 400, 100));
            chunks.push_back(rb::fmt_pcm(2, 44100, 16, 1, big));
            chunks.push_back(rb::list("INFO", {zstr("INAM", "Old")}, big));
            chunks.push_back(data());
            return rb::file(form, chunks, declared);
        };
        const Bytes probe = build(0);
        const Bytes original = build(probe.size() - 8);
        Wav w(original);
        const Result r = plan_for(w, set(Field::Comment, std::string(3000, 'c')));
        CHECK(r.plan.mode == PlanMode::Rebuild);
        CHECK(r.form.id == (big ? "RIFX" : (form == rb::Form::Rf64 ? "RF64" : "BW64")));
        CHECK(r.form.size == r.file.size() - 8);
        if (sixty_four) CHECK(r.form.size32 == 0xFFFFFFFFu);
        if (big) CHECK(rd(r.file, 4, 4, true) == r.file.size() - 8);
        CHECK(data_of(r.file) == data_of(original));
        check_verified(w, r.plan);
        Wav back(r.file);
        REQUIRE(back.info_tag());
        CHECK(back.info_tag()->items.size() == 2);
        // a change that fills the list exactly stays in place and needs no patch
        const Result same = plan_for(w, set(Field::Title, "New"));
        CHECK(same.plan.mode == PlanMode::InPlace);
        CHECK(same.plan.patches.empty());
        CHECK(same.file.size() == original.size());
    }
}

TEST_CASE("wav plan: an RF64 file with a real 32-bit size gets that field patched too", "[wavplan]") {
    auto build = [&](uint64_t riff_size, std::optional<uint32_t> declared = {}) {
        return rb::file(rb::Form::Rf64, {rb::ds64(riff_size, 400, 100), rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), data()}, declared);
    };
    const Bytes probe = build(0);
    const Bytes original = build(probe.size() - 8, static_cast<uint32_t>(probe.size() - 8));
    Wav w(original);
    const Result r = plan_for(w, set(Field::Comment, std::string(3000, 'c')));
    REQUIRE(r.plan.patches.size() == 2);
    CHECK(r.form.size32 == r.file.size() - 8);
    CHECK(rd(r.file, 20, 8, false) == r.file.size() - 8);
    check_verified(w, r.plan);
}

TEST_CASE("wav plan: an RF64 form without a ds64 chunk is written in place only; the rebuild is refused", "[wavplan]") {
    // a real 32-bit size and no ds64 chunk: the reader takes the 32-bit size; riffSize has nowhere to be patched
    const std::vector<rb::Chunk> chunks = {rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), junk(100), data()};
    const Bytes probe = rb::file(rb::Form::Rf64, chunks);
    const Bytes original = rb::file(rb::Form::Rf64, chunks, static_cast<uint32_t>(probe.size() - 8));
    Wav w(original);
    const Result in_place = plan_for(w, set(Field::Title, "A longer title"));
    CHECK(in_place.plan.mode == PlanMode::InPlace);
    check_verified(w, in_place.plan);
    CHECK(plan_status(original, set(Field::Comment, std::string(3000, 'c'))) == AG4_UNSUPPORTED);
    // 0xFFFFFFFF and no ds64: the form claims to run past the file
    CHECK(plan_status(probe, set(Field::Title, "x")) == AG4_UNSUPPORTED);
}

TEST_CASE("wav plan: refusals - bytes in front that are no tag, unreadable chunks, a chunk past the form, a damaged INFO list", "[wavplan]") {
    const Bytes plain = wav({rb::fmt_pcm(2, 44100, 16), data()});

    // 1. (the front ID3v2 tag is written since K1: see the [front] tests)

    // 2. 9 bytes behind data that are no chunk (an ID with a control byte), counted in the form size
    Bytes ragged = plain;
    for (int i = 0; i < 9; ++i) ragged.push_back(i == 0 ? std::byte{1} : std::byte{'a'});
    const uint32_t ragged_size = static_cast<uint32_t>(ragged.size() - 8);
    for (int i = 0; i < 4; ++i) ragged[static_cast<size_t>(4 + i)] = static_cast<std::byte>((ragged_size >> (8 * i)) & 0xFF);
    CHECK(plan_status(ragged, set(Field::Title, "x")) == AG4_UNSUPPORTED);

    // 3. a data chunk whose declared size runs 100 bytes past the form
    rb::Chunk long_data = data();
    long_data.declared_size = 500;
    CHECK(plan_status(wav({rb::fmt_pcm(2, 44100, 16), long_data}), set(Field::Title, "x")) == AG4_UNSUPPORTED);

    // 4. a LIST/INFO with a subchunk that runs past the list
    rb::Chunk bad = zstr("INAM", "Old");
    bad.declared_size = 100;
    CHECK(plan_status(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {bad}), data()}), set(Field::Title, "x")) == AG4_UNSUPPORTED);

    // 5. a form whose declared size runs past the file
    CHECK(plan_status(rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), data()}, static_cast<uint32_t>(plain.size() - 8 + 100)), set(Field::Title, "x")) ==
          AG4_UNSUPPORTED);

    // the refusals come before the empty edit set is looked at
    CHECK(plan_status(ragged, EditSet()) == AG4_UNSUPPORTED);
}

TEST_CASE("wav plan: with SecondaryTags Leave the trailing tags behind the form are copied and stay outside the form size", "[wavplan]") {
    Bytes original = wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), data()});
    const Bytes v1 = writecheck::id3v1_tag();
    original.insert(original.end(), v1.begin(), v1.end());
    Wav w(original);
    const Result r = plan_for(w, set(Field::Comment, std::string(3000, 'c')), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE));
    CHECK(r.plan.mode == PlanMode::Rebuild);
    REQUIRE(r.file.size() > 128);
    CHECK(writecheck::slice(r.file, r.file.size() - 128, 128) == v1);
    CHECK(r.form.size == r.file.size() - 128 - 8);
    check_verified(w, r.plan);
}

TEST_CASE("wav plan: strategies - AlwaysRebuild, InPlaceOnly, an empty edit set, removals only on a file without tags", "[wavplan]") {
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), junk(100), data()}));
    const Result forced = plan_for(w, set(Field::Title, "A longer title"), with_int(AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD));
    CHECK(forced.plan.mode == PlanMode::Rebuild);
    CHECK(forced.plan.patches.size() == 1);
    CHECK(forced.form.size == forced.file.size() - 8);
    check_verified(w, forced.plan);

    const MemorySource src = w.source();
    CHECK(status_of([&] { plan_wav_save(w.model(), src, set(Field::Comment, std::string(3000, 'c')), with_int(AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY)); }) ==
          AG4_UNSUPPORTED);
    CHECK(plan_for(w, set(Field::Title, "A longer title"), with_int(AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY)).plan.mode == PlanMode::InPlace);

    const Result none = plan_for(w, EditSet());
    CHECK(all_copies(none.plan));
    CHECK(none.file == w.bytes());

    Wav bare(wav({rb::fmt_pcm(2, 44100, 16), data()}));
    EditSet removal;
    removal.remove(Field::Title);
    const Result nothing = plan_for(bare, removal);
    CHECK(all_copies(nothing.plan));
    CHECK(nothing.file == bare.bytes());
    CHECK_FALSE(nothing.plan.infos.empty());

    // a new list needs a rebuild
    const MemorySource bare_src = bare.source();
    CHECK(status_of([&] { plan_wav_save(bare.model(), bare_src, set(Field::Title, "x"), with_int(AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY)); }) ==
          AG4_UNSUPPORTED);
}

TEST_CASE("wav plan: an INFO list that loses its last subchunk is removed (P2)", "[wavplan]") {
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), junk(100), data()}));
    EditSet removal;
    removal.remove(Field::Title);
    const Result r = plan_for(w, removal);
    CHECK(r.plan.mode == PlanMode::Rebuild);
    CHECK(find(r.form, "LIST") == nullptr);
    const ParsedChunk* j = find(r.form, "JUNK");
    REQUIRE(j);
    CHECK(j->size == 100);   // the JUNK behind the list stays
    CHECK(r.form.size == r.file.size() - 8);
    CHECK(data_of(r.file) == data_of(w.bytes()));
    check_verified(w, r.plan);
    Wav back(r.file);
    CHECK(back.info_tag() == nullptr);
}

TEST_CASE("wav plan: the other subchunks of the list stay as they are, a second INFO list is not changed", "[wavplan]") {
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old"), zstr("IXYZ", "keep me")}), rb::list("INFO", {zstr("IART", "Second")}), data()}));
    const Result r = plan_for(w, set(Field::Title, "New"));
    Wav back(r.file);
    REQUIRE(back.info_tag());
    CHECK(back.info_tag()->items.size() == 2);
    CHECK(back.info_tag()->items[1].key == "IXYZ");
    CHECK(back.info_tag()->items[1].texts[0] == "keep me");
    CHECK_FALSE(r.plan.infos.empty());
    check_verified(w, r.plan);
}


namespace {

const Item* item_of(const TagInstance* t, const std::string& key) {
    if (!t) return nullptr;
    for (const Item& i : t->items)
        if (i.key == key) return &i;
    return nullptr;
}

std::string text_of(const TagInstance* t, const std::string& key) {
    const Item* i = item_of(t, key);
    return i && !i->texts.empty() ? i->texts[0] : std::string("<none>");
}

// The zero bytes between the last item of an ID3v2 tag and its end.
uint64_t padding_of(const TagInstance* t) {
    uint64_t used = t->range.offset + 10;
    for (const Item& i : t->items) used = std::max<uint64_t>(used, i.raw.end());
    return t->range.end() - used;
}

bool has_warning(const WritePlan& p, const std::string& needle) {
    for (const std::string& w : p.warnings)
        if (w.find(needle) != std::string::npos) return true;
    return false;
}

std::vector<std::string> ids_of(const Form& f) {
    std::vector<std::string> out;
    for (const ParsedChunk& c : f.chunks) out.push_back(c.id);
    return out;
}

Bytes info_and_id3(const Bytes& tag, bool upper = false) {
    return wav({rb::fmt_pcm(2, 44100, 16), rb::id3(tag, upper), rb::list("INFO", {zstr("INAM", "Old")}), data()});
}

}  // namespace

TEST_CASE("wav plan: the id3 chunk is the primary - a title that fits the tag's padding goes in place, only the tag is emitted", "[wavplan][id3]") {
    Wav w(info_and_id3(writecheck::id3v2_tag(246, "Old", "Old artist")));
    const Result r = plan_for(w, set(Field::Title, "New"));
    CHECK(r.plan.mode == PlanMode::InPlace);
    CHECK(r.plan.patches.empty());
    CHECK(r.file.size() == w.bytes().size());
    const ParsedChunk* chunk = find(r.form, "id3 ");
    REQUIRE(chunk);
    CHECK(writecheck::slice(r.file, chunk->offset, 8) == writecheck::slice(w.bytes(), chunk->offset, 8));   // the chunk header is unchanged
    size_t tag_emits = 0;
    for (const Step& s : r.plan.steps)
        if (s.kind == StepKind::Emit && is_id3v2_tag_bytes(s.bytes)) {
            ++tag_emits;
            CHECK(s.bytes.size() == 246);
        }
    CHECK(tag_emits == 1);
    check_verified(w, r.plan);
    Wav back(r.file);
    CHECK(text_of(back.id3_tag(), "TIT2") == "New");
    CHECK(text_of(back.id3_tag(), "TPE1") == "Old artist");
    CHECK(text_of(back.info_tag(), "INAM") == "New");   // SyncExisting: the secondary INFO follows
    CHECK(data_of(r.file) == data_of(w.bytes()));
}

TEST_CASE("wav plan: an id3 chunk that outgrows its payload and the JUNK behind it is a rebuild with PaddingId3v2 bytes of padding; the ID stays as stored",
          "[wavplan][id3]") {
    Wav w(info_and_id3(writecheck::id3v2_tag(46, "Old", "Old artist"), true));
    const Result r = plan_for(w, set(Field::Lyrics, std::string(5000, 'l')), with_int(AG4_OPT_PADDING_ID3V2, 300));
    CHECK(r.plan.mode == PlanMode::Rebuild);
    REQUIRE(r.plan.patches.size() == 1);
    CHECK(r.form.size == r.file.size() - 8);
    CHECK(find(r.form, "id3 ") == nullptr);
    const ParsedChunk* chunk = find(r.form, "ID3 ");
    REQUIRE(chunk);
    check_verified(w, r.plan);
    Wav back(r.file);
    REQUIRE(back.id3_tag());
    CHECK(padding_of(back.id3_tag()) == 300);
    CHECK(back.id3_tag()->range.length == chunk->size);
    CHECK(item_of(back.id3_tag(), "USLT"));
    CHECK(text_of(back.id3_tag(), "TIT2") == "Old");
    CHECK(data_of(r.file) == data_of(w.bytes()));
}

TEST_CASE("wav plan: an odd tag keeps its pad byte apart from the tag in a rebuild", "[wavplan][id3]") {
    Wav w(info_and_id3(writecheck::id3v2_tag(46, "Old", "Old artist")));
    for (const uint64_t padding : {101, 102}) {
        const Result r = plan_for(w, set(Field::Lyrics, std::string(2000, 'l')), with_int(AG4_OPT_PADDING_ID3V2, static_cast<int64_t>(padding)));
        const ParsedChunk* chunk = find(r.form, "id3 ");
        REQUIRE(chunk);
        CHECK((chunk->size % 2 == 1) == chunk->padded);
        check_verified(w, r.plan);
        Wav back(r.file);
        CHECK(text_of(back.id3_tag(), "TIT2") == "Old");
        CHECK(padding_of(back.id3_tag()) == padding);
        CHECK(item_of(back.info_tag(), "INAM"));
        CHECK(data_of(r.file) == data_of(w.bytes()));
    }
}

TEST_CASE("wav plan: SecondaryTags - SyncExisting rewrites INFO, Leave copies it, Remove drops it", "[wavplan][id3]") {
    Wav w(info_and_id3(writecheck::id3v2_tag(246, "Old", "Old artist")));
    {
        const Result r = plan_for(w, set(Field::Title, "New"), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_SYNC_EXISTING));
        check_verified(w, r.plan);
        Wav back(r.file);
        CHECK(text_of(back.info_tag(), "INAM") == "New");
        CHECK(text_of(back.id3_tag(), "TIT2") == "New");
    }
    {
        const Result r = plan_for(w, set(Field::Title, "New"), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE));
        check_verified(w, r.plan);
        Wav back(r.file);
        CHECK(text_of(back.info_tag(), "INAM") == "Old");
        CHECK(text_of(back.id3_tag(), "TIT2") == "New");
        CHECK(r.plan.mode == PlanMode::InPlace);
    }
    {
        const Result r = plan_for(w, set(Field::Title, "New"), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE));
        check_verified(w, r.plan);
        CHECK(r.plan.mode == PlanMode::Rebuild);
        CHECK(find(r.form, "LIST") == nullptr);
        bool removed = false;
        for (const Step& s : r.plan.steps)
            if (s.kind == StepKind::Removed) removed = removed || s.reason == "SecondaryTagPolicy::Remove";
        CHECK(removed);
        Wav back(r.file);
        CHECK(back.info_tag() == nullptr);
        CHECK(text_of(back.id3_tag(), "TIT2") == "New");
        CHECK(r.form.size == r.file.size() - 8);
        CHECK(data_of(r.file) == data_of(w.bytes()));
    }
}

TEST_CASE("wav plan: a disc number in a file with INFO only creates an id3 chunk in front of the data (O3); it takes the INFO values too (P1)", "[wavplan][id3]") {
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "T"), zstr("IART", "A")}), data()}));
    {
        const Result r = plan_for(w, set(Field::Disc, "5"));
        CHECK(r.plan.mode == PlanMode::Rebuild);
        const std::vector<std::string> ids = ids_of(r.form);
        REQUIRE(ids.size() >= 3);
        CHECK(ids[ids.size() - 2] == "id3 ");
        CHECK(ids.back() == "data");
        check_verified(w, r.plan);
        Wav back(r.file);
        CHECK(text_of(back.id3_tag(), "TPOS") == "5");
        CHECK(text_of(back.id3_tag(), "TIT2") == "T");
        CHECK(text_of(back.id3_tag(), "TPE1") == "A");
        REQUIRE(back.info_tag());   // INFO stays (SyncExisting)
        CHECK(text_of(back.info_tag(), "INAM") == "T");
        CHECK(r.form.size == r.file.size() - 8);
        CHECK(data_of(r.file) == data_of(w.bytes()));
    }
    {
        const Result r = plan_for(w, set(Field::Disc, "5"), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE));
        check_verified(w, r.plan);
        CHECK(find(r.form, "LIST") == nullptr);
        Wav back(r.file);
        CHECK(text_of(back.id3_tag(), "TIT2") == "T");
        CHECK(text_of(back.id3_tag(), "TPE1") == "A");
        CHECK(text_of(back.id3_tag(), "TPOS") == "5");
    }
}

TEST_CASE("wav plan: the edited INFO fields are not copied into the new id3 chunk from the old INFO values", "[wavplan][id3]") {
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "T"), zstr("IART", "A")}), data()}));
    EditSet e;
    e.set(Field::Disc, "5");
    e.set(Field::Title, "Edited");
    const Result r = plan_for(w, e);
    Wav back(r.file);
    CHECK(text_of(back.id3_tag(), "TIT2") == "Edited");
    CHECK(text_of(back.id3_tag(), "TPE1") == "A");
    CHECK(text_of(back.info_tag(), "INAM") == "Edited");
    check_verified(w, r.plan);
}

TEST_CASE("wav plan: a value INFO cannot encode creates an id3 chunk (O5); as secondary the INFO field stays with a warning", "[wavplan][id3]") {
    {
        // without a CSET the list takes any text: ISO 8859-1 where that holds it, else UTF-8
        Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), data()}));
        const Result r = plan_for(w, set(Field::Title, "\xE2\x82\xAC"));
        check_verified(w, r.plan);
        Wav back(r.file);
        CHECK(back.id3_tag() == nullptr);
        CHECK(text_of(back.info_tag(), "INAM") == "\xE2\x82\xAC");
        CHECK(r.plan.warnings.empty());
    }
    {
        Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::cset(28591), rb::list("INFO", {zstr("INAM", "Old")}), data()}));
        const Result r = plan_for(w, set(Field::Title, "\xE2\x82\xAC"));
        check_verified(w, r.plan);
        Wav back(r.file);
        CHECK(text_of(back.id3_tag(), "TIT2") == "\xE2\x82\xAC");
        CHECK(text_of(back.info_tag(), "INAM") == "Old");
        CHECK(has_warning(r.plan, "Title"));
        CHECK(data_of(r.file) == data_of(w.bytes()));
    }
    {
        Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::cset(437), rb::list("INFO", {zstr("INAM", "Old")}), data()}));
        const Result r = plan_for(w, set(Field::Title, "plain"));
        check_verified(w, r.plan);
        Wav back(r.file);
        CHECK(text_of(back.id3_tag(), "TIT2") == "plain");
        CHECK(text_of(back.info_tag(), "INAM") == "Old");
        CHECK(has_warning(r.plan, "Title"));
    }
}

TEST_CASE("wav plan: a file without tags and a disc number - both are new: INFO with its JUNK first, then the id3 chunk, in front of the data", "[wavplan][id3]") {
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), data()}));
    EditSet e;
    e.set(Field::Title, "T");
    e.set(Field::Disc, "1");
    const Result r = plan_for(w, e);
    CHECK(r.plan.mode == PlanMode::Rebuild);
    const std::vector<std::string> expected = {"fmt ", "LIST", "JUNK", "id3 ", "data"};
    CHECK(ids_of(r.form) == expected);
    CHECK(r.form.size == r.file.size() - 8);
    check_verified(w, r.plan);
    Wav back(r.file);
    CHECK(text_of(back.info_tag(), "INAM") == "T");
    CHECK(text_of(back.id3_tag(), "TIT2") == "T");
    CHECK(text_of(back.id3_tag(), "TPOS") == "1");
    CHECK(data_of(r.file) == data_of(w.bytes()));
}

TEST_CASE("wav plan: Rating and ReplayGain go into the id3 chunk; a damaged id3 tag is refused", "[wavplan][id3][rating]") {
    const Bytes with_id3 = info_and_id3(writecheck::id3v2_tag(128));
    CHECK(plan_status(with_id3, set(Field::Rating, "3")) == AG4_OK);
    CHECK(plan_status(with_id3, set(Field::Rating, "x")) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(plan_status(with_id3, set(Field::ReplayGainTrack, "-3.5 dB")) == AG4_OK);
    CHECK(plan_status(wav({rb::fmt_pcm(2, 44100, 16), data()}), set(Field::Rating, "3")) == AG4_OK);

    // an id3 chunk whose tag is cut: the tag claims 246 bytes, the chunk holds 40
    Bytes tag = writecheck::id3v2_tag(246);
    tag.resize(40);
    CHECK(plan_status(info_and_id3(tag), set(Field::Title, "x")) == AG4_UNSUPPORTED);
    // a chunk with no tag in it
    CHECK(plan_status(info_and_id3(Bytes(40, std::byte{'z'})), set(Field::Track, "1")) == AG4_UNSUPPORTED);
}

TEST_CASE("wav plan: an id3 chunk with JUNK behind it uses the JUNK as room; strategies apply to the id3 chunk too", "[wavplan][id3]") {
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::id3(writecheck::id3v2_tag(60, "Old", "Old artist")), junk(100), data()}));
    const Result r = plan_for(w, set(Field::Comment, std::string(30, 'c')));
    CHECK(r.plan.mode == PlanMode::InPlace);
    CHECK(r.file.size() == w.bytes().size());
    check_verified(w, r.plan);
    Wav back(r.file);
    CHECK(item_of(back.id3_tag(), "COMM"));
    CHECK(find(r.form, "JUNK") == nullptr);   // the JUNK is absorbed into the tag's room
    CHECK(plan_for(w, set(Field::Comment, std::string(30, 'c')), with_int(AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD)).plan.mode == PlanMode::Rebuild);
    const MemorySource src = w.source();
    CHECK(status_of([&] { plan_wav_save(w.model(), src, set(Field::Lyrics, std::string(5000, 'l')), with_int(AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY)); }) ==
          AG4_UNSUPPORTED);
}

TEST_CASE("wav plan: removing a field INFO lacks on a file with INFO but without id3 says there is nothing to remove", "[wavplan][id3]") {
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), data()}));
    EditSet removal;
    removal.remove(Field::Lyrics);
    const Result r = plan_for(w, removal);
    CHECK(all_copies(r.plan));
    CHECK(r.file == w.bytes());
    CHECK_FALSE(r.plan.infos.empty());
}

// ---- Task 10a: the tags around the form (K1): the ID3v2 tag in front of it and the ID3v1 tag behind it

namespace {

Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const Bytes& p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}

const TagInstance* front_of(const Wav& w) {
    for (const TagInstance& t : w.model().tags)
        if (t.type == TagType::Id3v2_3 || t.type == TagType::Id3v2_4 || t.type == TagType::Id3v2_2)
            if (t.position == TagPosition::Start) return &t;
    return nullptr;
}

// The form of a file with a tag in front: it starts where the front tag ends.
Form form_behind(const Wav& w) {
    const TagInstance* f = front_of(w);
    REQUIRE(f);
    return parse_form(w.bytes(), f->range.end());
}

// Where the form starts: behind the ID3v2 tag at the start of the file (its synchsafe size read by hand), else at 0.
uint64_t form_start(const Bytes& file) {
    if (file.size() < 10 || file[0] != std::byte{'I'}) return 0;
    uint64_t n = 0;
    for (size_t i = 6; i < 10; ++i) n = (n << 7) | static_cast<uint64_t>(file[i]);
    return 10 + n;
}

Bytes data_after_tag(const Bytes& file) { return payload(file, *find(parse_form(file, form_start(file)), "data")); }

Bytes form_bytes(const Bytes& file, uint64_t begin) {
    const Form f = parse_form(file, begin);
    return writecheck::slice(file, begin, 8 + f.size);
}

// The ID3v1 field at [at, at + n) decoded from the layout of id3.org by hand: up to the first NUL, trailing blanks cut.
std::string v1_text(const Bytes& file, uint64_t tag_at, uint64_t at, uint64_t n) {
    std::string s;
    for (uint64_t i = 0; i < n; ++i) {
        const char c = static_cast<char>(file[static_cast<size_t>(tag_at + at + i)]);
        if (c == 0) break;
        s.push_back(c);
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

std::string v1_title(const Bytes& file) { return v1_text(file, file.size() - 128, 3, 30); }

Bytes lyrics3v2() {
    const std::string fields = "IND0000200";
    char size[8];
    std::snprintf(size, sizeof size, "%06d", static_cast<int>(11 + fields.size()));
    return b("LYRICSBEGIN" + fields + size + "LYRICS200");
}

Bytes plain_form() { return wav({rb::fmt_pcm(2, 44100, 16), data()}); }

Bytes front_form(const Bytes& tag, const std::vector<rb::Chunk>& chunks) { return cat({tag, wav(chunks)}); }

}  // namespace

TEST_CASE("wav plan: a front tag with room takes the title in place and the form stays byte for byte (K1b)", "[wavplan][front]") {
    Wav w(cat({writecheck::id3v2_tag(300, "Old", "Old artist"), plain_form()}));
    const Result r = plan_for(w, set(Field::Title, "New"));
    CHECK(r.plan.mode == PlanMode::InPlace);
    CHECK(r.plan.patches.empty());
    CHECK(r.file.size() == w.bytes().size());
    CHECK(form_bytes(r.file, 300) == form_bytes(w.bytes(), 300));
    check_verified(w, r.plan);
    Wav back(r.file);
    REQUIRE(front_of(back));
    CHECK(text_of(front_of(back), "TIT2") == "New");
    CHECK(text_of(front_of(back), "TPE1") == "Old artist");
}

TEST_CASE("wav plan: a front tag that outgrows its length is rebuilt with PaddingId3v2 bytes of padding; the form behind it is copied (K1b)", "[wavplan][front]") {
    Wav w(cat({writecheck::id3v2_tag(60, "Old", "Old artist"), plain_form()}));
    const MemorySource src = w.source();
    const WritePlan plan = plan_wav_save(w.model(), src, set(Field::Lyrics, std::string(2000, 'l')), with_int(AG4_OPT_PADDING_ID3V2, 321));
    const Bytes file = apply_plan(plan, w.bytes());
    CHECK(plan.mode == PlanMode::Rebuild);
    CHECK(plan.patches.empty());   // the form is copied, its size field is what it was
    check_verified(w, plan);
    Wav back(file);
    REQUIRE(front_of(back));
    CHECK(padding_of(front_of(back)) == 321);
    CHECK(item_of(front_of(back), "USLT"));
    CHECK(text_of(front_of(back), "TIT2") == "Old");
    CHECK(form_bytes(file, front_of(back)->range.end()) == form_bytes(w.bytes(), 60));
    CHECK(file.size() == w.bytes().size() - 60 + front_of(back)->range.length);
    CHECK(status_of([&] { plan_wav_save(w.model(), src, set(Field::Lyrics, std::string(2000, 'l')), with_int(AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY)); }) ==
          AG4_UNSUPPORTED);
    // padding above MaxPadding left by a shorter tag: not in place either
    CHECK(status_of([&] {
              ConfigValues c;
              for (const int32_t id : {AG4_OPT_PADDING_ID3V2, AG4_OPT_PADDING_MP4, AG4_OPT_PADDING_FLAC, AG4_OPT_PADDING_ASF, AG4_OPT_PADDING_OPUS_TAGS, AG4_OPT_PADDING_RIFF})
                  c.assign_int(id, 5);
              c.assign_int(AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY);
              c.assign_int(AG4_OPT_MAX_PADDING, 10);
              c.validate();
              plan_wav_save(w.model(), src, set(Field::Title, "x"), c);
          }) == AG4_UNSUPPORTED);
}

TEST_CASE("wav plan: a front tag and an INFO list - SyncExisting rewrites the list and patches the form size, Leave copies it, Remove drops it (K1c)",
          "[wavplan][front]") {
    const Bytes original = front_form(writecheck::id3v2_tag(300, "Old", "Old artist"), {rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), data()});
    Wav w(original);
    const std::string title = "A much longer title than the old one";
    {
        const Result r = plan_for(w, set(Field::Title, title), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_SYNC_EXISTING));
        CHECK(r.plan.mode == PlanMode::Rebuild);
        REQUIRE(r.plan.patches.size() == 1);
        check_verified(w, r.plan);
        Wav back(r.file);
        CHECK(text_of(front_of(back), "TIT2") == title);
        CHECK(text_of(back.info_tag(), "INAM") == title);
        const Form f = form_behind(back);
        CHECK(f.size == r.file.size() - 300 - 8);   // the form size counts from the form header, not from the start of the file
        CHECK(data_after_tag(r.file) == data_after_tag(original));
    }
    {
        const Result r = plan_for(w, set(Field::Title, title), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE));
        CHECK(r.plan.mode == PlanMode::InPlace);
        check_verified(w, r.plan);
        Wav back(r.file);
        CHECK(text_of(front_of(back), "TIT2") == title);
        CHECK(text_of(back.info_tag(), "INAM") == "Old");
        CHECK(form_bytes(r.file, 300) == form_bytes(original, 300));
    }
    {
        const Result r = plan_for(w, set(Field::Title, title), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE));
        check_verified(w, r.plan);
        Wav back(r.file);
        CHECK(text_of(front_of(back), "TIT2") == title);
        CHECK(back.info_tag() == nullptr);
        CHECK(find(form_behind(back), "LIST") == nullptr);
        CHECK(form_behind(back).size == r.file.size() - 300 - 8);
    }
}

TEST_CASE("wav plan: a front tag and an id3 chunk - the front tag is the primary, the chunk follows SecondaryTags (K1a)", "[wavplan][front]") {
    const Bytes original = front_form(writecheck::id3v2_tag(300, "Old", "Old artist"),
                                      {rb::fmt_pcm(2, 44100, 16), rb::id3(writecheck::id3v2_tag(246, "Old", "Chunk artist")), data()});
    Wav w(original);
    {
        const Result r = plan_for(w, set(Field::Title, "New"));   // SyncExisting
        check_verified(w, r.plan);
        CHECK(r.plan.mode == PlanMode::InPlace);
        Wav back(r.file);
        CHECK(text_of(front_of(back), "TIT2") == "New");
        CHECK(text_of(back.id3_tag(), "TIT2") == "New");
        CHECK(text_of(back.id3_tag(), "TPE1") == "Chunk artist");
        CHECK(r.file.size() == original.size());
    }
    {
        const Result r = plan_for(w, set(Field::Title, "New"), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE));
        check_verified(w, r.plan);
        Wav back(r.file);
        CHECK(text_of(front_of(back), "TIT2") == "New");
        CHECK(text_of(back.id3_tag(), "TIT2") == "Old");
        CHECK(form_bytes(r.file, 300) == form_bytes(original, 300));
    }
    {
        const Result r = plan_for(w, set(Field::Title, "New"), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE));
        check_verified(w, r.plan);
        CHECK(r.plan.mode == PlanMode::Rebuild);
        Wav back(r.file);
        CHECK(text_of(front_of(back), "TIT2") == "New");
        CHECK(back.id3_tag() == nullptr);
        CHECK(find(form_behind(back), "id3 ") == nullptr);
        CHECK(form_behind(back).size == r.file.size() - 300 - 8);
        CHECK(data_after_tag(r.file) == data_after_tag(original));
    }
}

TEST_CASE("wav plan: a front tag never gets a new id3 chunk or a new INFO list (K1c)", "[wavplan][front]") {
    Wav w(front_form(writecheck::id3v2_tag(300), {rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), data()}));
    const Result r = plan_for(w, set(Field::Track, "5"));
    check_verified(w, r.plan);
    Wav back(r.file);
    CHECK(text_of(front_of(back), "TRCK") == "5");
    CHECK(back.id3_tag() == nullptr);
    CHECK(find(form_behind(back), "id3 ") == nullptr);
    CHECK(text_of(back.info_tag(), "INAM") == "Old");
    // a form without any tag chunk behind a front tag gets no INFO list either
    Wav bare(cat({writecheck::id3v2_tag(300), plain_form()}));
    const Result s = plan_for(bare, set(Field::Title, "T"));
    Wav back2(s.file);
    CHECK(back2.info_tag() == nullptr);
    CHECK(form_behind(back2).chunks.size() == 2);
    CHECK(s.plan.mode == PlanMode::InPlace);
}

TEST_CASE("wav plan: the ID3v1 tag behind the form follows SecondaryTags, with and without a front tag (K1d)", "[wavplan][front]") {
    const Bytes v1 = writecheck::id3v1_tag("Old v1", "Old artist");
    const Bytes front = writecheck::id3v2_tag(300, "Old", "Old artist");
    const Bytes info_form = wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), junk(100), data()});
    for (const bool with_front : {true, false}) {
        const Bytes original = with_front ? cat({front, info_form, v1}) : cat({info_form, v1});
        Wav w(original);
        {   // SyncExisting
            const Result r = plan_for(w, set(Field::Title, "New"));
            check_verified(w, r.plan);
            CHECK(r.file.size() == original.size());
            CHECK(v1_title(r.file) == "New");
            CHECK(v1_text(r.file, r.file.size() - 128, 33, 30) == "Old artist");   // untouched slots stay
            CHECK(writecheck::slice(r.file, r.file.size() - 128, 3) == b("TAG"));
        }
        {   // an edit that no ID3v1 field holds leaves the tag alone
            const Result r = plan_for(w, set(Field::Composer, "Someone"));
            check_verified(w, r.plan);
            CHECK(writecheck::slice(r.file, r.file.size() - 128, 128) == v1);
        }
        {   // Leave
            const Result r = plan_for(w, set(Field::Title, "New"), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE));
            check_verified(w, r.plan);
            CHECK(writecheck::slice(r.file, r.file.size() - 128, 128) == v1);
        }
        {   // Remove
            const Result r = plan_for(w, set(Field::Title, "New"), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE));
            check_verified(w, r.plan);
            Wav back(r.file);
            CHECK(back.first(TagType::Id3v1) == nullptr);
            CHECK(field_values(back.model(), Field::Album) == std::vector<std::string>{"Old album"});   // E1: what the tag alone held reads on, so the file need not shrink
            bool removed = false;
            for (const Step& s : r.plan.steps) removed = removed || (s.kind == StepKind::Removed && s.source.length == 128);
            CHECK(removed);
        }
        {   // Remove, a tag whose one value the edit replaces: nothing moves, and the file ends 128 bytes earlier
            Bytes only = writecheck::id3v1_tag("Old v1", "", 0, 255);
            std::fill(only.begin() + 63, only.begin() + 125, std::byte{0});
            const Bytes tagged = with_front ? cat({front, info_form, only}) : cat({info_form, only});
            Wav t(tagged);
            const Result r = plan_for(t, set(Field::Title, "New"), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE));
            check_verified(t, r.plan);
            CHECK(r.file.size() + 128 + (with_front ? 24 : 0) == tagged.size());   // next to a front tag the INFO list of 24 bytes goes too
            CHECK(Wav(r.file).first(TagType::Id3v1) == nullptr);
        }
    }
}

TEST_CASE("wav plan: a rebuild of the form leaves the ID3v1 tag behind it intact and outside the form size", "[wavplan][front]") {
    const Bytes v1 = writecheck::id3v1_tag();
    const Bytes original = cat({writecheck::id3v2_tag(300), wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), data()}), v1});
    Wav w(original);
    const Result r = plan_for(w, set(Field::Comment, std::string(3000, 'c')), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE));
    check_verified(w, r.plan);
    CHECK(r.plan.mode == PlanMode::Rebuild);
    CHECK(writecheck::slice(r.file, r.file.size() - 128, 128) == v1);
    Wav back(r.file);
    CHECK(form_behind(back).size == r.file.size() - front_of(back)->range.length - 128 - 8);
    CHECK(data_after_tag(r.file) == data_after_tag(original));
}

TEST_CASE("wav plan: a Lyrics3 tag between the form and the ID3v1 tag is copied with an info; removing the ID3v1 tag warns (K1d)", "[wavplan][front]") {
    const Bytes lyrics = lyrics3v2();
    const Bytes v1 = writecheck::id3v1_tag();
    const Bytes original = cat({wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), junk(100), data()}), lyrics, v1});
    Wav w(original);
    const Result r = plan_for(w, set(Field::Title, "New"), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE));
    check_verified(w, r.plan);
    CHECK(has_warning(r.plan, "Lyrics3"));
    CHECK(Wav(r.file).first(TagType::Id3v1) == nullptr);
    CHECK(writecheck::slice(r.file, r.file.size() - lyrics.size(), lyrics.size()) == lyrics);
    {   // a tag whose one value the edit replaces: nothing moves, and the file ends 128 bytes earlier, with the Lyrics3 tag
        Bytes only = writecheck::id3v1_tag("Old v1", "", 0, 255);
        std::fill(only.begin() + 63, only.begin() + 125, std::byte{0});
        const Bytes tagged = cat({wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), junk(100), data()}), lyrics, only});
        Wav t(tagged);
        const Result shorter = plan_for(t, set(Field::Title, "New"), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE));
        check_verified(t, shorter.plan);
        CHECK(shorter.file.size() + 128 == tagged.size());
        CHECK(writecheck::slice(shorter.file, shorter.file.size() - lyrics.size(), lyrics.size()) == lyrics);
    }
    bool info = false;
    for (const std::string& s : r.plan.infos) info = info || s.find("Lyrics3") != std::string::npos;
    CHECK(info);
    // SyncExisting: the Lyrics3 tag is copied with the info, the ID3v1 tag is synchronised
    const Result s = plan_for(w, set(Field::Title, "New"));
    CHECK(v1_title(s.file) == "New");
    CHECK_FALSE(has_warning(s.plan, "Lyrics3"));
    CHECK(writecheck::slice(s.file, s.file.size() - 128 - lyrics.size(), lyrics.size()) == lyrics);
}

TEST_CASE("wav plan: removals on a file without INFO and id3 still reach the ID3v1 tag", "[wavplan][front]") {
    const Bytes original = cat({plain_form(), writecheck::id3v1_tag("Old v1")});
    Wav w(original);
    EditSet removal;
    removal.remove(Field::Title);
    const Result r = plan_for(w, removal);
    check_verified(w, r.plan);
    CHECK(v1_title(r.file).empty());
    CHECK(r.file.size() == original.size());
    CHECK(form_bytes(r.file, 0) == form_bytes(original, 0));
}

TEST_CASE("wav plan: a tagless file still gets a new INFO list and never a front tag (K1e)", "[wavplan][front]") {
    Wav w(plain_form());
    const Result r = plan_for(w, set(Field::Title, "T"));
    Wav back(r.file);
    CHECK(front_of(back) == nullptr);
    REQUIRE(back.info_tag());
    CHECK(text_of(back.info_tag(), "INAM") == "T");
    CHECK(r.file[0] == std::byte{'R'});
}

TEST_CASE("wav plan: refusals behind a front tag - an unreadable tag, a form past the end of the file (K1e)", "[wavplan][front]") {
    // the reader accepts every header that the probe takes for a tag, so the model of an unreadable tag is made by hand: the layout keeps the node, the tag is gone
    const Bytes tagged = cat({writecheck::id3v2_tag(256), plain_form()});
    Wav w(tagged);
    FileModel unreadable = w.model();
    unreadable.tags.erase(std::remove_if(unreadable.tags.begin(), unreadable.tags.end(), [](const TagInstance& t) { return t.position == TagPosition::Start; }),
                          unreadable.tags.end());
    const MemorySource src = w.source();
    CHECK(status_of([&] { plan_wav_save(unreadable, src, set(Field::Title, "x"), ConfigValues()); }) == AG4_UNSUPPORTED);
    CHECK(status_of([&] { plan_wav_save(unreadable, src, EditSet(), ConfigValues()); }) == AG4_UNSUPPORTED);   // before the empty edit set is looked at

    // an ID3v2.2 tag with the compression flag is read as empty and refused by the serializer
    Bytes compressed = writecheck::id3v2_tag(256);
    compressed[3] = std::byte{2};
    compressed[5] = std::byte{0x40};
    CHECK(plan_status(cat({compressed, plain_form()}), set(Field::Title, "x")) == AG4_UNSUPPORTED);

    const Bytes tag = writecheck::id3v2_tag(256);
    const Bytes past = cat({tag, rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), data()}, static_cast<uint32_t>(plain_form().size() - 8 + 100))});
    CHECK(plan_status(past, set(Field::Title, "x")) == AG4_UNSUPPORTED);
}

TEST_CASE("wav plan: an empty edit set copies a file with a front tag; a second front tag is copied with an info", "[wavplan][front]") {
    const Bytes original = cat({writecheck::id3v2_tag(300), plain_form()});
    Wav w(original);
    const Result none = plan_for(w, EditSet());
    CHECK(all_copies(none.plan));
    CHECK(none.file == original);
    const Bytes twice = cat({writecheck::id3v2_tag(300, "First"), writecheck::id3v2_tag(100, "Second"), plain_form()});
    Wav t(twice);
    const Result r = plan_for(t, set(Field::Title, "New"));
    check_verified(t, r.plan);
    CHECK(writecheck::slice(r.file, 300, 100) == writecheck::slice(twice, 300, 100));
    CHECK_FALSE(r.plan.infos.empty());
}

TEST_CASE("wav plan: InPlaceOnly refuses a rebuild that only the tags behind the form cause (Remove drops the ID3v1 tag)", "[wavplan][front]") {
    ConfigValues c;
    c.assign_int(AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY);
    c.assign_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE);
    c.validate();
    const Bytes v1 = writecheck::id3v1_tag();
    // the form window path: INFO primary, the title fits in place, only the dropped ID3v1 tag shortens the file
    const Bytes with_info = cat({wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), junk(100), data()}), v1});
    CHECK(plan_status(with_info, set(Field::Title, "New"), c) == AG4_UNSUPPORTED);
    // a front tag
    CHECK(plan_status(cat({writecheck::id3v2_tag(300), with_info}), set(Field::Title, "New"), c) == AG4_UNSUPPORTED);
    // the removals-only path of a tagless form
    EditSet removal;
    removal.remove(Field::Title);
    CHECK(plan_status(cat({plain_form(), v1}), removal, c) == AG4_UNSUPPORTED);
}

// ---- the final review of the slice

namespace {

bool has_info(const WritePlan& p, const std::string& needle) {
    for (const std::string& s : p.infos)
        if (s.find(needle) != std::string::npos) return true;
    return false;
}

std::string field_of(const TagInstance* t, Field f) {
    REQUIRE(t);
    const std::vector<std::string> v = field_values(*t, f);
    return v.empty() ? std::string("<none>") : v[0];
}

}  // namespace

TEST_CASE("wav plan: a model with an id3 tag but no id3 chunk in the form is an internal error, not an index out of range", "[wavplan][id3]") {
    Wav plain(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), data()}));
    Wav with_chunk(info_and_id3(writecheck::id3v2_tag(246, "Old", "Old artist")));
    REQUIRE(with_chunk.id3_tag());
    FileModel m = plain.model();
    m.tags.push_back(*with_chunk.id3_tag());   // a tag of the model that no chunk of the form stands behind
    const MemorySource src = plain.source();
    CHECK(status_of([&] { plan_wav_save(m, src, set(Field::Title, "x"), ConfigValues()); }) == AG4_INTERNAL);
}

TEST_CASE("wav plan: a BW64 form with a real 32-bit size gets the ds64 riffSize and the 32-bit field patched (R1)", "[wavplan]") {
    auto build = [&](uint64_t riff_size, std::optional<uint32_t> declared = {}) {
        return rb::file(rb::Form::Bw64, {rb::ds64(riff_size, 400, 100), rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), data()}, declared);
    };
    const Bytes probe = build(0);
    const Bytes original = build(probe.size() - 8, static_cast<uint32_t>(probe.size() - 8));
    Wav w(original);
    const Result r = plan_for(w, set(Field::Comment, std::string(3000, 'c')));
    REQUIRE(r.plan.patches.size() == 2);
    CHECK(r.form.id == "BW64");
    CHECK(r.form.size32 == r.file.size() - 8);
    CHECK(rd(r.file, 20, 8, false) == r.file.size() - 8);
    check_verified(w, r.plan);
}

TEST_CASE("wav plan: a removal that the ID3v1 tag behind the form takes is not 'nothing to remove'", "[wavplan][front]") {
    const Bytes v1 = writecheck::id3v1_tag("Old v1");
    {   // no tags in the form: the removal reaches the ID3v1 tag only
        Wav w(cat({plain_form(), v1}));
        EditSet removal;
        removal.remove(Field::Title);
        const Result r = plan_for(w, removal);
        CHECK(v1_title(r.file).empty());
        CHECK_FALSE(has_info(r.plan, "nothing to remove"));
        // Leave: nothing changes, so the info is true
        const Result left = plan_for(w, removal, with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE));
        CHECK(has_info(left.plan, "nothing to remove"));
    }
    {   // INFO without the field: the track byte of the ID3v1 tag is cleared
        Wav w(cat({wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), data()}), v1}));
        EditSet removal;
        removal.remove(Field::Track);
        const Result r = plan_for(w, removal);
        CHECK(static_cast<uint8_t>(r.file[r.file.size() - 2]) == 0);
        CHECK_FALSE(has_info(r.plan, "nothing to remove"));
        // a field neither INFO nor ID3v1 holds: the info stays
        EditSet other;
        other.remove(Field::Lyrics);
        CHECK(has_info(plan_for(w, other).plan, "nothing to remove"));
    }
}

TEST_CASE("wav plan: SecondaryTags Remove next to an id3 chunk moves the INFO-only values into the tag first (R2)", "[wavplan][id3]") {
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::id3(writecheck::id3v2_tag(400, "Old", "Tag artist")),
               rb::list("INFO", {zstr("INAM", "Info title"), zstr("IART", "Info artist"), zstr("ISFT", "Soft"), zstr("ICMT", "A comment"), zstr("IENG", "Eng")}),
               data()}));
    const Result r = plan_for(w, set(Field::Title, "New"), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE));
    check_verified(w, r.plan);
    CHECK(find(r.form, "LIST") == nullptr);
    Wav back(r.file);
    CHECK(back.info_tag() == nullptr);
    CHECK(field_of(back.id3_tag(), Field::Title) == "New");           // the edit
    CHECK(field_of(back.id3_tag(), Field::Artist) == "Tag artist");   // held by the tag: not overwritten by INFO
    CHECK(field_of(back.id3_tag(), Field::Encoder) == "Soft");        // only INFO held it
    CHECK(field_of(back.id3_tag(), Field::Comment) == "A comment");
    CHECK(r.form.size == r.file.size() - 8);
    CHECK(data_of(r.file) == data_of(w.bytes()));
    // an edit of a field removes it: the INFO value does not come back
    EditSet e;
    e.remove(Field::Comment);
    const Result gone = plan_for(w, e, with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE));
    Wav back2(gone.file);
    CHECK(field_of(back2.id3_tag(), Field::Comment) == "<none>");
    CHECK(field_of(back2.id3_tag(), Field::Encoder) == "Soft");
    // Leave and SyncExisting do not move anything
    const Result left = plan_for(w, set(Field::Title, "New"), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE));
    CHECK(field_of(Wav(left.file).id3_tag(), Field::Encoder) == "<none>");
}

TEST_CASE("wav plan: SecondaryTags Remove next to a front tag moves the INFO-only values into the front tag first (R2)", "[wavplan][front]") {
    const Bytes original = front_form(writecheck::id3v2_tag(400, "Old", "Tag artist"),
                                      {rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Info title"), zstr("IART", "Info artist"), zstr("ISFT", "Soft"), zstr("IENG", "Eng")}), data()});
    Wav w(original);
    const Result r = plan_for(w, set(Field::Title, "New"), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE));
    check_verified(w, r.plan);
    Wav back(r.file);
    CHECK(back.info_tag() == nullptr);
    CHECK(field_of(front_of(back), Field::Title) == "New");
    CHECK(field_of(front_of(back), Field::Artist) == "Tag artist");
    CHECK(field_of(front_of(back), Field::Encoder) == "Soft");
    CHECK(form_behind(back).size == r.file.size() - front_of(back)->range.length - 8);
    CHECK(data_after_tag(r.file) == data_after_tag(original));
}

TEST_CASE("wav plan: R2 moves no INFO value that an id3 chunk other than the primary holds: the field reads as before", "[wavplan][id3]") {
    const auto tag_of = [](std::initializer_list<std::pair<std::string, std::string>> frames) {
        namespace ib = writecheck::ib;
        Bytes body;
        for (const auto& [frame, text] : frames) {
            Bytes data = ib::b({0});
            ib::put(data, ib::text(text));
            ib::put(body, ib::frame(frame, data, 0, 3));
        }
        return ib::tag_bytes(3, 0, body, 400);
    };
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::id3(tag_of({{"TPE1", "id3artist"}})), rb::list("INFO", {zstr("INAM", "Info title"), zstr("ICRD", "2001"), zstr("ICMT", "note")}),
               rb::id3(tag_of({{"TIT2", "id3title"}, {"TYER", "1999"}})), data()}));
    REQUIRE(field_values(w.model(), Field::Title) == std::vector<std::string>{"id3title"});
    const Result r = plan_for(w, set(Field::Album, "L"), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE));
    check_verified(w, r.plan);
    CHECK(find(r.form, "LIST") == nullptr);
    Wav back(r.file);
    CHECK(field_values(back.model(), Field::Title) == std::vector<std::string>{"id3title"});
    CHECK(field_values(back.model(), Field::Year) == std::vector<std::string>{"1999"});
    CHECK(field_of(back.id3_tag(), Field::Title) == "<none>");     // F1: they read on from the second chunk, which stays copied
    CHECK(field_of(back.id3_tag(), Field::Date) == "<none>");
    CHECK(field_of(back.id3_tag(), Field::Comment) == "note");
    CHECK(field_of(back.id3_tag(), Field::Album) == "L");
    REQUIRE(r.form.chunks.size() == 4);
    CHECK(payload(r.file, r.form.chunks[2]) == payload(w.bytes(), parse_form(w.bytes()).chunks[3]));
}

namespace {

const std::vector<Field> kAllFields = {Field::Title, Field::Artist, Field::Album, Field::AlbumArtist, Field::Composer, Field::Genre, Field::Year, Field::Date, Field::Track, Field::TrackTotal, Field::Disc,
                                       Field::DiscTotal, Field::Comment, Field::Lyrics, Field::Copyright, Field::Encoder, Field::Bpm, Field::Isrc, Field::Compilation};

Bytes frames_tag(std::initializer_list<std::pair<std::string, std::string>> frames, size_t padding = 400) {
    namespace ib = writecheck::ib;
    Bytes body;
    for (const auto& [frame, text] : frames) {
        Bytes data = ib::b({0});
        ib::put(data, ib::text(text));
        ib::put(body, ib::frame(frame, data, 0, 3));
    }
    if ((body.size() + padding) % 2 != 0) ++padding;   // an even tag: no pad byte behind the chunk
    return ib::tag_bytes(3, 0, body, padding);
}

Bytes v1_with_title(const std::string& title) {
    Bytes v1 = writecheck::id3v1_tag(title, "", 0, 255);
    std::fill(v1.begin() + 63, v1.begin() + 125, std::byte{0});
    return v1;
}

Bytes joined(const Bytes& one, const Bytes& two) {
    Bytes out = one;
    out.insert(out.end(), two.begin(), two.end());
    return out;
}

// E1: every field the edits do not name reads the same before and after.
void check_unedited_read_the_same(const Bytes& before, const Bytes& after, const EditSet& e) {
    Wav a(before), z(after);
    for (const Field f : kAllFields) {
        if (e.find(f)) continue;
        INFO("field " << static_cast<int>(f));
        CHECK(field_values(z.model(), f) == field_values(a.model(), f));
    }
}

}  // namespace

TEST_CASE("wav plan: Remove - a field only a dropped id3 chunk holds moves into the front tag and reads the same (E1)", "[wavplan][front]") {
    const Bytes original = front_form(frames_tag({{"TPE1", "front artist"}}),
                                      {rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "info title")}), rb::id3(frames_tag({{"TIT2", "chunk title"}, {"TCOM", "chunk composer"}})), data()});
    Wav w(original);
    REQUIRE(field_values(w.model(), Field::Title) == std::vector<std::string>{"chunk title"});
    const EditSet e = set(Field::Album, "L");
    const Result r = plan_for(w, e, with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE));
    Wav back(r.file);
    CHECK(back.info_tag() == nullptr);
    CHECK(back.id3_tag() == nullptr);
    CHECK(field_of(front_of(back), Field::Title) == "chunk title");
    CHECK(field_of(front_of(back), Field::Composer) == "chunk composer");
    check_unedited_read_the_same(original, r.file, e);
    check_verified(w, r.plan);
}

TEST_CASE("wav plan: Remove - a field only the ID3v1 tag holds moves into the primary, whichever it is (E1)", "[wavplan][id3]") {
    const Bytes v1 = v1_with_title("v1 title");
    const ConfigValues remove = with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE);
    const EditSet e = set(Field::Album, "L");
    {   // an id3 chunk
        const Bytes original = joined(wav({rb::fmt_pcm(2, 44100, 16), rb::id3(frames_tag({{"TPE1", "a"}})), data()}), v1);
        Wav w(original);
        REQUIRE(field_values(w.model(), Field::Title) == std::vector<std::string>{"v1 title"});
        const MemorySource src = w.source();
        const WritePlan plan = plan_wav_save(w.model(), src, e, remove);
        const Bytes after = apply_plan(plan, w.bytes());
        Wav back(after);
        CHECK(field_of(back.id3_tag(), Field::Title) == "v1 title");
        check_unedited_read_the_same(original, after, e);
        check_verified(w, plan);
    }
    {   // the INFO list: it takes what it can hold, and stays the primary
        const Bytes original = joined(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("IART", "a")}), junk(200), data()}), v1);
        Wav w(original);
        const EditSet artist = set(Field::Artist, "b");
        const MemorySource src = w.source();
        const WritePlan plan = plan_wav_save(w.model(), src, artist, remove);
        const Bytes after = apply_plan(plan, w.bytes());
        Wav back(after);
        CHECK(back.id3_tag() == nullptr);
        CHECK(text_of(back.info_tag(), "INAM") == "v1 title");
        check_unedited_read_the_same(original, after, artist);
        check_verified(w, plan);
    }
    {   // INFO takes the track of the ID3v1 tag too
        const Bytes original = joined(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "n")}), junk(200), data()}), writecheck::id3v1_tag("", "", 7, 255));
        Wav w(original);
        const EditSet title = set(Field::Title, "New");
        const MemorySource src = w.source();
        const WritePlan plan = plan_wav_save(w.model(), src, title, remove);
        const Bytes after = apply_plan(plan, w.bytes());
        Wav back(after);
        CHECK(back.id3_tag() == nullptr);
        CHECK(field_of(back.info_tag(), Field::Track) == "7");
        check_unedited_read_the_same(original, after, title);
        check_verified(w, plan);
    }
    {   // INFO cannot hold what the ID3v1 tag gives (a euro sign, and a CSET of ISO 8859-1): a new id3 chunk is the primary and takes INFO's values too (O3, P1)
        const Bytes original = joined(wav({rb::fmt_pcm(2, 44100, 16), rb::cset(28591), rb::list("INFO", {zstr("INAM", "n")}), junk(200), data()}), writecheck::id3v1_tag("", "\x80uro", 0, 255));
        Wav w(original);
        const EditSet title = set(Field::Title, "New");
        const MemorySource src = w.source();
        const WritePlan plan = plan_wav_save(w.model(), src, title, remove);
        const Bytes after = apply_plan(plan, w.bytes());
        Wav back(after);
        REQUIRE(back.id3_tag());
        CHECK(field_of(back.id3_tag(), Field::Artist) == "\xE2\x82\xAC" "uro");
        CHECK(field_of(back.id3_tag(), Field::Title) == "New");
        check_unedited_read_the_same(original, after, title);
        check_verified(w, plan);
    }
    {   // ... and the INFO value it replaces reads on: the INAM nobody edited is in the new chunk
        Bytes euro = writecheck::id3v1_tag("", "", 7, 255);
        euro[63] = std::byte{0x80};   // the album begins with a euro sign
        const Bytes original = joined(wav({rb::fmt_pcm(2, 44100, 16), rb::cset(28591), rb::list("INFO", {zstr("INAM", "n")}), junk(200), data()}), euro);
        Wav w(original);
        const EditSet artist = set(Field::Artist, "b");
        const MemorySource src = w.source();
        const WritePlan plan = plan_wav_save(w.model(), src, artist, remove);
        const Bytes after = apply_plan(plan, w.bytes());
        Wav back(after);
        REQUIRE(back.id3_tag());
        CHECK(field_of(back.id3_tag(), Field::Title) == "n");
        CHECK(back.info_tag() == nullptr);
        check_unedited_read_the_same(original, after, artist);
        check_verified(w, plan);
    }
    {   // no tag but the ID3v1 tag: a removal of another field does not lose the value it holds
        const Bytes original = joined(wav({rb::fmt_pcm(2, 44100, 16), data()}), v1);
        Wav w(original);
        const MemorySource src = w.source();
        const WritePlan plan = plan_wav_save(w.model(), src, removal_of(Field::Artist), remove);
        const Bytes after = apply_plan(plan, w.bytes());
        CHECK(field_values(Wav(after).model(), Field::Title) == std::vector<std::string>{"v1 title"});
        check_verified(w, plan);
    }
    {   // Leave and SyncExisting move nothing from another tag
        const Bytes original = joined(wav({rb::fmt_pcm(2, 44100, 16), rb::id3(frames_tag({{"TPE1", "a"}})), data()}), v1);
        Wav w(original);
        for (const int64_t policy : {AG4_SECONDARY_LEAVE, AG4_SECONDARY_SYNC_EXISTING}) {
            const MemorySource src = w.source();
            const WritePlan plan = plan_wav_save(w.model(), src, e, with_int(AG4_OPT_SECONDARY_TAGS, policy));
            const Bytes after = apply_plan(plan, w.bytes());
            Wav back(after);
            CHECK(field_of(back.id3_tag(), Field::Title) == "<none>");
            check_verified(w, plan);
        }
    }
}

TEST_CASE("wav plan: Remove - Year and Date are one field; a Year edit is not undone by the Date another tag shows (E1)", "[wavplan][id3]") {
    const Bytes v1 = writecheck::id3v1_tag("", "");
    const ConfigValues remove = with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE);
    const Bytes original = joined(wav({rb::fmt_pcm(2, 44100, 16), rb::id3(frames_tag({{"TIT2", "t"}})), data()}), v1);
    Wav w(original);
    REQUIRE(field_values(w.model(), Field::Date) == std::vector<std::string>{"1999"});
    {
        const MemorySource src = w.source();
        const WritePlan plan = plan_wav_save(w.model(), src, set(Field::Year, "2001"), remove);
        const Bytes after = apply_plan(plan, w.bytes());
        CHECK(field_values(Wav(after).model(), Field::Year) == std::vector<std::string>{"2001"});
        CHECK_FALSE(has_warning(plan, "Year and Date"));
        check_verified(w, plan);
    }
    {
        const EditSet e = set(Field::Title, "x");
        const MemorySource src = w.source();
        const WritePlan plan = plan_wav_save(w.model(), src, e, remove);
        const Bytes after = apply_plan(plan, w.bytes());
        CHECK(field_values(Wav(after).model(), Field::Date) == std::vector<std::string>{"1999"});
        CHECK_FALSE(has_warning(plan, "Year and Date"));
        check_unedited_read_the_same(original, after, e);
        check_verified(w, plan);
    }
}

TEST_CASE("wav plan: removals only on a file whose only tag is an unreadable id3 chunk are refused (C2)", "[wavplan][id3]") {
    const Bytes original = wav({rb::fmt_pcm(2, 44100, 16), rb::id3(Bytes(40, std::byte{'z'})), data()});
    std::string message;
    Wav w(original);
    const MemorySource src = w.source();
    CHECK(status_of([&] { plan_wav_save(w.model(), src, removal_of(Field::Title), ConfigValues()); }, &message) == AG4_UNSUPPORTED);
    CHECK(message.find("holds no readable") != std::string::npos);
    CHECK(plan_status(original, removal_of(Field::Lyrics)) == AG4_UNSUPPORTED);
    // nothing to do: the file is copied
    const Result none = plan_for(w, EditSet());
    CHECK(all_copies(none.plan));
    CHECK(none.file == original);
    check_verified(w, none.plan);
}

TEST_CASE("wav plan: a removal of a field a second id3 chunk still holds gives a warning naming the field (C4)", "[wavplan][id3]") {
    const Bytes first = writecheck::id3v2_tag(246, "Old", "Old artist"), second = writecheck::id3v2_tag(246, "Second", "Second artist");
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::id3(first), data(), rb::id3(second)}));
    {
        const Result r = plan_for(w, removal_of(Field::Title));
        CHECK(has_warning(r.plan, "second ID3 chunk still holds Title"));
        CHECK(has_info(r.plan, "second id3"));
        REQUIRE(r.form.chunks.size() == 4);
        CHECK(payload(r.file, r.form.chunks[3]) == second);
        CHECK(field_values(Wav(r.file).model(), Field::Title) == std::vector<std::string>{"Second"});
        check_verified(w, r.plan);
    }
    {   // it does not hold the Album; a value that is set is no removal
        const Result r = plan_for(w, removal_of(Field::Album));
        CHECK_FALSE(has_warning(r.plan, "second ID3"));
        check_verified(w, r.plan);
        const Result s = plan_for(w, set(Field::Title, "New"));
        CHECK_FALSE(has_warning(s.plan, "second ID3"));
        check_verified(w, s.plan);
    }
}

TEST_CASE("wav plan: a second id3 chunk without a readable tag is copied with the info too (C4)", "[wavplan][id3]") {
    const Bytes garbage(40, std::byte{'z'});
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::id3(writecheck::id3v2_tag(246, "Old", "Old artist")), data(), rb::id3(garbage)}));
    const Result r = plan_for(w, set(Field::Title, "New"));
    REQUIRE(r.form.chunks.size() == 4);
    CHECK(payload(r.file, r.form.chunks[3]) == garbage);
    CHECK(has_info(r.plan, "second id3"));
    check_verified(w, r.plan);
    Wav one(wav({rb::fmt_pcm(2, 44100, 16), rb::id3(writecheck::id3v2_tag(246, "Old", "Old artist")), data()}));
    const Result s = plan_for(one, set(Field::Title, "New"));
    CHECK_FALSE(has_info(s.plan, "second id3"));
    check_verified(one, s.plan);
    // the first chunk is no second one: a removal from it alone gives no warning
    const Result gone = plan_for(one, removal_of(Field::Title));
    CHECK_FALSE(has_warning(gone.plan, "second ID3"));
    check_verified(one, gone.plan);
}

TEST_CASE("wav plan: a removal that Leave keeps because INFO is secondary to a new id3 chunk gives a warning naming the field (C5)", "[wavplan][id3]") {
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), data()}));
    EditSet e;
    e.set(Field::Disc, "5");
    e.remove(Field::Title);
    {
        const Result r = plan_for(w, e, with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE));
        CHECK(has_warning(r.plan, "INFO list still holds Title"));
        Wav back(r.file);
        CHECK(text_of(back.info_tag(), "INAM") == "Old");
        CHECK(field_values(back.model(), Field::Title) == std::vector<std::string>{"Old"});
        check_verified(w, r.plan);
    }
    {   // SyncExisting removes it: no warning
        const Result r = plan_for(w, e);
        CHECK_FALSE(has_warning(r.plan, "still holds"));
        CHECK(field_values(Wav(r.file).model(), Field::Title).empty());
        check_verified(w, r.plan);
    }
    {   // a field INFO does not hold: nothing is kept
        EditSet other;
        other.set(Field::Disc, "5");
        other.remove(Field::Artist);
        const Result r = plan_for(w, other, with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE));
        CHECK_FALSE(has_warning(r.plan, "still holds"));
        check_verified(w, r.plan);
    }
}

TEST_CASE("wav plan: Remove - a field read from a tag that stays is left alone: no new chunk, no growth, no refusal (F1)", "[wavplan][id3]") {
    const auto drop = [] { return with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE); };
    const auto fmt = [] { return rb::fmt_pcm(2, 44100, 16); };
    for (const char* key : {"Album", "Composer"}) {   // INFO can hold the first and not the second: neither moves
        const Bytes original = joined(wav({fmt(), rb::list("INFO", {zstr("INAM", "Old")}), junk(100), data()}), writecheck::ape_tag(key, "Ape value"));
        Wav w(original);
        const EditSet e = set(Field::Title, "New");
        const Result r = plan_for(w, e, drop());
        CHECK(r.file.size() == original.size());
        CHECK(Wav(r.file).id3_tag() == nullptr);
        check_unedited_read_the_same(original, r.file, e);
        check_verified(w, r.plan);
    }
    {   // INFO and a malformed APE Track
        const Bytes original = joined(wav({fmt(), rb::list("INFO", {zstr("INAM", "Old")}), data()}), writecheck::ape_tag("Track", "1/2/3"));
        Wav w(original);
        const EditSet e = set(Field::Title, "New");
        CHECK(plan_status(original, e, drop()) == AG4_OK);
        const Result r = plan_for(w, e, drop());
        CHECK(Wav(r.file).id3_tag() == nullptr);
        check_unedited_read_the_same(original, r.file, e);
        check_verified(w, r.plan);
    }
    {   // two id3 chunks with a malformed TRCK in the second
        const Bytes second = frames_tag({{"TRCK", "1/2/3"}});
        const Bytes original = wav({fmt(), rb::id3(frames_tag({{"TIT2", "Old"}})), rb::id3(second), data()});
        Wav w(original);
        const EditSet e = set(Field::Title, "New");
        CHECK(plan_status(original, e, drop()) == AG4_OK);
        const Result r = plan_for(w, e, drop());
        REQUIRE(r.form.chunks.size() == 4);
        CHECK(payload(r.file, r.form.chunks[2]) == second);
        CHECK(field_of(Wav(r.file).id3_tag(), Field::Track) == "<none>");
        check_unedited_read_the_same(original, r.file, e);
        check_verified(w, r.plan);
    }
    {   // a second INFO list stays: what it alone holds does not move
        const Bytes original = wav({fmt(), rb::list("INFO", {zstr("INAM", "Old")}), junk(100), rb::list("INFO", {zstr("IART", "second")}), data()});
        Wav w(original);
        const EditSet e = set(Field::Title, "New");
        const Result r = plan_for(w, e, drop());
        CHECK(r.file.size() == original.size());
        check_unedited_read_the_same(original, r.file, e);
        check_verified(w, r.plan);
    }
}

TEST_CASE("wav plan: Remove - the reader's precedence decides where a field is read from, not the order of the file (F1)", "[wavplan][id3]") {
    const auto drop = [] { return with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE); };
    const auto fmt = [] { return rb::fmt_pcm(2, 44100, 16); };
    {   // the ID3v1 tag is dropped and holds the Title too, but the reader takes it from the APE tag, which stays
        const Bytes original = joined(joined(wav({fmt(), rb::id3(frames_tag({{"TPE1", "a"}})), data()}), writecheck::ape_tag("Title", "Ape title")), writecheck::id3v1_tag("v1 title", "", 0, 255));
        Wav w(original);
        REQUIRE(field_values(w.model(), Field::Title) == std::vector<std::string>{"Ape title"});
        const EditSet e = set(Field::Artist, "b");
        const Result r = plan_for(w, e, drop());
        Wav back(r.file);
        CHECK(back.first(TagType::Id3v1) == nullptr);
        CHECK(field_of(back.id3_tag(), Field::Title) == "<none>");
        CHECK(field_of(back.id3_tag(), Field::Album) == "Old album");
        check_unedited_read_the_same(original, r.file, e);
        check_verified(w, r.plan);
    }
    {   // the other way round: the id3 chunk behind the front tag is dropped and the reader takes the Title from it, although an APE tag that stays holds it too
        const Bytes original = joined(front_form(frames_tag({{"TPE1", "f"}}), {fmt(), rb::id3(frames_tag({{"TIT2", "chunk title"}})), data()}), writecheck::ape_tag("Title", "Ape title"));
        Wav w(original);
        REQUIRE(field_values(w.model(), Field::Title) == std::vector<std::string>{"chunk title"});
        const EditSet e = set(Field::Artist, "b");
        const Result r = plan_for(w, e, drop());
        CHECK(field_of(front_of(Wav(r.file)), Field::Title) == "chunk title");
        check_unedited_read_the_same(original, r.file, e);
        check_verified(w, r.plan);
    }
}

TEST_CASE("wav plan: Remove - what a dropped ID3v1 tag holds still moves, also for the removal of a field it does not hold (F1, E1)", "[wavplan]") {
    Bytes v1 = writecheck::id3v1_tag("v1 title", "v1 artist", 0, 255);
    std::fill(v1.begin() + 63, v1.begin() + 125, std::byte{0});
    const Bytes original = joined(wav({rb::fmt_pcm(2, 44100, 16), data()}), v1);
    Wav w(original);
    const EditSet e = removal_of(Field::Album);
    const Result r = plan_for(w, e, with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE));
    Wav back(r.file);
    CHECK(back.first(TagType::Id3v1) == nullptr);
    CHECK(back.info_tag() != nullptr);
    check_unedited_read_the_same(original, r.file, e);
    check_verified(w, r.plan);
}

TEST_CASE("wav plan: Remove - every field no edit names reads the same, whether its tag is dropped or stays (F1)", "[wavplan][id3]") {
    const auto fmt = [] { return rb::fmt_pcm(2, 44100, 16); };
    const Bytes rich = frames_tag({{"TIT2", "c title"}, {"TPE1", "c artist"}, {"TALB", "c album"}, {"TPE2", "c albumartist"}, {"TCOM", "c composer"}, {"TCON", "Rock"}, {"TYER", "1999"}, {"TRCK", "3/12"},
                                   {"TPOS", "1/2"}, {"TCOP", "c copyright"}, {"TSSE", "c encoder"}, {"TBPM", "120"}, {"TSRC", "ISRC1"}, {"TCMP", "1"}});
    const Bytes other = frames_tag({{"TPE1", "other artist"}});
    const Bytes v1 = writecheck::id3v1_tag();
    const Bytes ape = writecheck::ape_tag("Album", "Ape album");
    const rb::Chunk info = rb::list("INFO", {zstr("INAM", "name"), zstr("IART", "auth"), zstr("ICMT", "note")});
    const Bytes info_form = wav({fmt(), info, data()});
    const std::vector<std::pair<const char*, Bytes>> files = {
        {"front, chunk", front_form(other, {fmt(), rb::id3(rich), data()})},
        {"front, chunk, ape", joined(front_form(other, {fmt(), rb::id3(rich), data()}), ape)},
        {"front, INFO", joined(other, info_form)},
        {"front, v1", joined(joined(other, wav({fmt(), data()})), v1)},
        {"chunk, second chunk", wav({fmt(), rb::id3(other), rb::id3(rich), data()})},
        {"chunk, INFO, v1", joined(wav({fmt(), info, rb::id3(other), data()}), v1)},
        {"INFO, second INFO", wav({fmt(), info, rb::list("INFO", {zstr("IPRD", "second")}), data()})},
        {"INFO, ape", joined(info_form, ape)},
        {"INFO, v1", joined(info_form, v1)},
        {"INFO, ape, v1", joined(joined(info_form, ape), v1)},
        {"v1 alone", joined(wav({fmt(), data()}), v1)},
        {"ape alone", joined(wav({fmt(), data()}), ape)},
    };
    EditSet removed;
    removed.remove(Field::Composer);
    for (const auto& [what, file] : files)
        for (const EditSet& e : {set(Field::Title, "New"), set(Field::Bpm, "99"), removed}) {
            INFO(what << ", edit of field " << static_cast<int>(e.edits()[0].field));
            Wav w(file);
            const MemorySource src = w.source();
            const WritePlan plan = plan_wav_save(w.model(), src, e, with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE));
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
    writecheck::ib::put(body, writecheck::ib::frame("TIT2", writecheck::ib::b({0, 'x'}), 0, 3));
    writecheck::ib::put(body, writecheck::ib::frame("TALB", writecheck::ib::b({1, 0xFF, 0xFE, 0xE5, 0x65, 0x2C, 0x67}), 0, 3));
    return writecheck::ib::tag_bytes(3, 0, body, 400);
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

TEST_CASE("wav plan: Remove - of 1/2/3 the number moves and the total is left out with one warning naming it (F2)", "[wavplan][front]") {
    const Bytes original = front_form(frames_tag({{"TPE1", "f"}}), {rb::fmt_pcm(2, 44100, 16), rb::id3(frames_tag({{"TRCK", "1/2/3"}, {"TPOS", "4/5/6"}, {"TCOM", "c"}})), data()});
    Wav w(original);
    const ConfigValues c = with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE);
    const EditSet e = set(Field::Album, "L");
    CHECK(plan_status(original, e, c) == AG4_OK);
    const Result r = plan_for(w, e, c);
    Wav back(r.file);
    CHECK(back.id3_tag() == nullptr);
    CHECK(field_values(back.model(), Field::Track) == std::vector<std::string>{"1"});
    CHECK(field_values(back.model(), Field::Disc) == std::vector<std::string>{"4"});
    CHECK(field_values(back.model(), Field::TrackTotal).empty());
    CHECK(field_values(back.model(), Field::DiscTotal).empty());
    CHECK(field_values(back.model(), Field::Composer) == std::vector<std::string>{"c"});
    CHECK(warnings_about(r.plan, "TrackTotal") == 1);
    CHECK(warnings_about(r.plan, "DiscTotal") == 1);
    CHECK(r.plan.warnings.size() == 2);
    check_verified(w, r.plan);
}

TEST_CASE("wav plan: Remove - a value Id3v2Encoding cannot represent is left out with one warning naming it (F2)", "[wavplan][front]") {
    const Bytes original = front_form(frames_tag({{"TPE1", "f"}}), {rb::fmt_pcm(2, 44100, 16), rb::id3(cjk_album_tag()), data()});
    Wav w(original);
    REQUIRE(field_values(w.model(), Field::Album) == std::vector<std::string>{kCjk});
    const ConfigValues c = latin1_with(AG4_SECONDARY_REMOVE);
    const EditSet e = set(Field::Composer, "L");
    CHECK(plan_status(original, e, c) == AG4_OK);
    const Result r = plan_for(w, e, c);
    Wav back(r.file);
    CHECK(field_values(back.model(), Field::Album).empty());
    CHECK(field_values(back.model(), Field::Title) == std::vector<std::string>{"x"});
    CHECK(warnings_about(r.plan, "Album") == 1);
    check_verified(w, r.plan);
}

TEST_CASE("wav plan: a value that is set keeps refusing; only unedited values are left out (F2)", "[wavplan][front]") {
    const Bytes file = front_form(frames_tag({{"TPE1", "f"}}), {rb::fmt_pcm(2, 44100, 16), rb::id3(cjk_album_tag()), data()});
    const ConfigValues drop = with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE);
    CHECK(plan_status(file, set(Field::Album, kCjk), latin1_with(AG4_SECONDARY_REMOVE)) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(plan_status(file, set(Field::Title, kCjk), latin1_with(AG4_SECONDARY_REMOVE)) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(plan_status(file, set(Field::TrackTotal, "2/3"), drop) == AG4_INVALID_ARGUMENT);
    CHECK(plan_status(file, set(Field::Track, "1/2/3"), drop) == AG4_INVALID_ARGUMENT);
    CHECK(plan_status(file, set(Field::DiscTotal, "2/3"), drop) == AG4_INVALID_ARGUMENT);
    CHECK(plan_status(file, set(Field::Disc, "1/2/3"), drop) == AG4_INVALID_ARGUMENT);
}

TEST_CASE("wav plan: an INFO value a new id3 chunk cannot represent stays in INFO and is left out of the chunk (F2, P1)", "[wavplan][id3]") {
    const rb::Chunk cset{"CSET", writecheck::ib::b({0xE9, 0xFD, 0, 0, 0, 0, 0, 0}), {}};   // code page 65001
    const Bytes original = wav({rb::fmt_pcm(2, 44100, 16), cset, rb::list("INFO", {zstr("INAM", kCjk)}), data()});
    Wav w(original);
    REQUIRE(field_values(w.model(), Field::Title) == std::vector<std::string>{kCjk});
    for (const int64_t policy : {AG4_SECONDARY_LEAVE, AG4_SECONDARY_SYNC_EXISTING}) {
        const ConfigValues c = latin1_with(policy);
        const EditSet e = set(Field::Disc, "5");
        CHECK(plan_status(original, e, c) == AG4_OK);
        const Result r = plan_for(w, e, c);
        Wav back(r.file);
        CHECK(field_of(back.id3_tag(), Field::Title) == "<none>");
        CHECK(field_of(back.id3_tag(), Field::Disc) == "5");
        CHECK(field_values(back.model(), Field::Title) == std::vector<std::string>{kCjk});
        CHECK(warnings_about(r.plan, "Title") == 1);
        check_verified(w, r.plan);
    }
}

TEST_CASE("wav plan: a field set to \"\" that still reads gives one warning naming it (F3)", "[wavplan][id3]") {
    const auto fmt = [] { return rb::fmt_pcm(2, 44100, 16); };
    const ConfigValues leave = with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE);
    {   // INFO under Leave next to a new id3 chunk
        Wav w(wav({fmt(), rb::list("INFO", {zstr("INAM", "One"), zstr("IART", "a")}), data()}));
        EditSet e;
        e.set(Field::Title, "");
        e.set(Field::Composer, "x");
        const Result r = plan_for(w, e, leave);
        CHECK(field_values(Wav(r.file).model(), Field::Title) == std::vector<std::string>{"One"});
        CHECK(warnings_about(r.plan, "Title") == 1);
        CHECK(has_warning(r.plan, "INFO list still holds Title"));
        check_verified(w, r.plan);
    }
    {   // INFO under Leave next to an existing id3 chunk
        Wav w(wav({fmt(), rb::list("INFO", {zstr("INAM", "One")}), rb::id3(frames_tag({{"TIT2", "Id3"}})), data()}));
        const Result r = plan_for(w, set(Field::Title, ""), leave);
        CHECK(field_values(Wav(r.file).model(), Field::Title) == std::vector<std::string>{"One"});
        CHECK(warnings_about(r.plan, "Title") == 1);
        check_verified(w, r.plan);
    }
    {   // SyncExisting writes it into INFO: it reads empty, no warning
        Wav w(wav({fmt(), rb::list("INFO", {zstr("INAM", "One")}), rb::id3(frames_tag({{"TIT2", "Id3"}})), data()}));
        const Result r = plan_for(w, set(Field::Title, ""));
        CHECK(field_values(Wav(r.file).model(), Field::Title).empty());
        CHECK(warnings_about(r.plan, "Title") == 0);
        check_verified(w, r.plan);
    }
    {   // a second INFO list, one warning
        Wav w(wav({fmt(), rb::list("INFO", {zstr("INAM", "One")}), rb::list("INFO", {zstr("INAM", "second")}), data()}));
        const Result r = plan_for(w, set(Field::Title, ""));
        CHECK(field_values(Wav(r.file).model(), Field::Title) == std::vector<std::string>{"second"});
        CHECK(warnings_about(r.plan, "Title") == 1);
        check_verified(w, r.plan);
    }
}

TEST_CASE("wav plan: a new id3 chunk is still created for \"\" and holds its empty frames: the bytes stay (F3 is AIFF only)", "[wavplan][id3]") {
    namespace ib = writecheck::ib;
    const auto fmt = [] { return rb::fmt_pcm(2, 44100, 16); };
    EditSet e;
    e.set(Field::Title, "");
    e.set(Field::Composer, "");
    Wav w(wav({fmt(), data()}));
    const Result r = plan_for(w, e, with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE));
    Bytes frames;
    ib::put(frames, ib::frame("TIT2", ib::b({1, 0xFF, 0xFE}), 0, 3));
    ib::put(frames, ib::frame("TCOM", ib::b({1, 0xFF, 0xFE}), 0, 3));
    CHECK(r.file == wav({fmt(), rb::id3(ib::tag_bytes(3, 0, frames, 4096)), data()}));
    check_verified(w, r.plan);
}

TEST_CASE("wav plan: Remove - a set Track or Disc with a slash reads as set: the total of a dropped tag is not taken (I3)", "[wavplan][front]") {
    const Bytes original = front_form(frames_tag({{"TPE1", "f"}}), {rb::fmt_pcm(2, 44100, 16), rb::id3(frames_tag({{"TRCK", "3/9"}, {"TPOS", "1/3"}})), data()});
    Wav w(original);
    const ConfigValues c = with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE);
    const auto reads = [](const Result& r, Field f) { return field_values(Wav(r.file).model(), f); };
    using V = std::vector<std::string>;
    {
        const Result r = plan_for(w, set(Field::Track, "5/12"), c);
        CHECK(reads(r, Field::Track) == V{"5"});
        CHECK(reads(r, Field::TrackTotal) == V{"12"});
        CHECK(reads(r, Field::DiscTotal) == V{"3"});   // the other pair moves
        check_verified(w, r.plan);
    }
    {
        const Result r = plan_for(w, set(Field::Track, "5/"), c);
        CHECK(reads(r, Field::Track) == V{"5"});
        CHECK(reads(r, Field::TrackTotal).empty());
        check_verified(w, r.plan);
    }
    {
        const Result r = plan_for(w, set(Field::Disc, "2/7"), c);
        CHECK(reads(r, Field::Disc) == V{"2"});
        CHECK(reads(r, Field::DiscTotal) == V{"7"});
        CHECK(reads(r, Field::TrackTotal) == V{"9"});
        check_verified(w, r.plan);
    }
    {   // without a slash the number keeps the total the reader shows
        const Result r = plan_for(w, set(Field::Disc, "2"), c);
        CHECK(reads(r, Field::Disc) == V{"2"});
        CHECK(reads(r, Field::DiscTotal) == V{"3"});
        check_verified(w, r.plan);
    }
}

TEST_CASE("wav plan: a removed field that still reads gives one warning naming it; a field that reads empty gives none (E3)", "[wavplan][id3]") {
    const auto fmt = [] { return rb::fmt_pcm(2, 44100, 16); };
    const rb::Chunk info = rb::list("INFO", {zstr("INAM", "x")});
    const rb::Chunk info_other = rb::list("INFO", {zstr("IART", "a")});
    const Bytes title_tag = frames_tag({{"TIT2", "tag title"}});
    const Bytes other_tag = frames_tag({{"TPE1", "tag artist"}});
    const Bytes v1 = v1_with_title("v1 title");
    const Bytes ape = writecheck::ape_tag("Title", "ape title");
    const Bytes info_form = wav({fmt(), info, data()});
    const Bytes id3_and_info = wav({fmt(), info, rb::id3(title_tag), data()});
    const std::vector<std::pair<const char*, Bytes>> files = {
        {"INFO", info_form},
        {"INFO, v1", joined(info_form, v1)},
        {"INFO, ape", joined(info_form, ape)},
        {"two INFO, the first holds it", wav({fmt(), info, rb::list("INFO", {zstr("INAM", "second")}), data()})},
        {"two INFO, the second alone holds it", wav({fmt(), info_other, rb::list("INFO", {zstr("INAM", "second")}), data()})},
        {"id3 and INFO", id3_and_info},
        {"id3 and two INFO", wav({fmt(), info, rb::list("INFO", {zstr("INAM", "second")}), rb::id3(title_tag), data()})},
        {"two id3", wav({fmt(), rb::id3(title_tag), rb::id3(frames_tag({{"TIT2", "second"}})), data()})},
        {"no tag, v1", joined(wav({fmt(), data()}), v1)},
        {"front and INFO", joined(title_tag, info_form)},
        {"front without the field and INFO", joined(other_tag, info_form)},
        {"front and id3", joined(title_tag, wav({fmt(), rb::id3(title_tag), data()}))},
    };
    EditSet alone, with_track, empty, empty_with_track;
    alone.remove(Field::Title);
    with_track.remove(Field::Title);
    with_track.set(Field::Track, "5");
    empty.set(Field::Title, "");   // F3
    empty_with_track.set(Field::Title, "");
    empty_with_track.set(Field::Track, "5");
    for (const auto& [what, file] : files)
        for (const int64_t policy : {AG4_SECONDARY_SYNC_EXISTING, AG4_SECONDARY_LEAVE, AG4_SECONDARY_REMOVE})
            for (const EditSet* e : {&alone, &with_track, &empty, &empty_with_track}) {
                INFO(what << ", policy " << policy << ", edits " << (e == &alone ? "removal" : e == &with_track ? "removal, Track" : e == &empty ? "empty" : "empty, Track"));
                Wav w(file);
                const MemorySource src = w.source();
                const WritePlan plan = plan_wav_save(w.model(), src, *e, with_int(AG4_OPT_SECONDARY_TAGS, policy));
                const Bytes after = apply_plan(plan, w.bytes());
                const bool reads = !field_values(Wav(after).model(), Field::Title).empty();
                const auto count = std::count_if(plan.warnings.begin(), plan.warnings.end(), [](const std::string& s) { return s.find("still holds Title") != std::string::npos; });
                CHECK(count == (reads ? 1 : 0));
                check_verified(w, plan);
            }
}

TEST_CASE("wav plan: the warning of E3 names a second INFO list and an INFO list under Leave next to an existing primary (E3)", "[wavplan][id3]") {
    {
        Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "x")}), rb::list("INFO", {zstr("INAM", "second")}), data()}));
        const MemorySource src = w.source();
        const WritePlan plan = plan_wav_save(w.model(), src, removal_of(Field::Title), ConfigValues());
        CHECK(has_warning(plan, "second INFO list still holds Title"));
        CHECK(field_values(Wav(apply_plan(plan, w.bytes())).model(), Field::Title) == std::vector<std::string>{"second"});
        check_verified(w, plan);
    }
    {
        Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "x")}), rb::id3(frames_tag({{"TIT2", "tag"}})), data()}));
        const MemorySource src = w.source();
        const WritePlan plan = plan_wav_save(w.model(), src, removal_of(Field::Title), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE));
        CHECK(has_warning(plan, "INFO list still holds Title"));
        CHECK(field_values(Wav(apply_plan(plan, w.bytes())).model(), Field::Title) == std::vector<std::string>{"x"});
        check_verified(w, plan);
    }
}

TEST_CASE("wav plan: the warning of E3 names the tag the field is read from, not the first holder in the file (M1)", "[wavplan][id3]") {
    Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "x")}), rb::id3(frames_tag({{"TPE1", "a"}})), rb::id3(frames_tag({{"TIT2", "second"}})), data()}));
    const Result r = plan_for(w, removal_of(Field::Title), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE));
    CHECK(field_values(Wav(r.file).model(), Field::Title) == std::vector<std::string>{"second"});
    CHECK(has_warning(r.plan, "a second ID3 chunk still holds Title"));
    CHECK_FALSE(has_warning(r.plan, "INFO list still holds Title"));
    check_verified(w, r.plan);
}

TEST_CASE("wav plan: a rewrite that loses bytes behind the tag in the id3 chunk gives one info with their count, zero bytes none (E4)", "[wavplan][id3]") {
    const Bytes tag = frames_tag({{"TIT2", "Old"}}, 100);
    const auto infos_about = [](const WritePlan& p) { return std::count_if(p.infos.begin(), p.infos.end(), [](const std::string& s) { return s.find("behind its tag") != std::string::npos; }); };
    {
        Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::id3(joined(tag, b("KEEPME!!"))), data()}));
        const Result r = plan_for(w, set(Field::Title, "New"));
        CHECK(infos_about(r.plan) == 1);
        CHECK(std::any_of(r.plan.infos.begin(), r.plan.infos.end(), [](const std::string& s) { return s.find("8 bytes behind its tag") != std::string::npos; }));
        check_verified(w, r.plan);
    }
    {   // RIFX: the size in the header is big endian, the bytes are the same
        Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::id3(joined(tag, b("KEEPME!!"))), data()}, rb::Form::Rifx));
        const Result r = plan_for(w, set(Field::Title, "New"));
        CHECK(infos_about(r.plan) == 1);
        check_verified(w, r.plan);
    }
    {   // zero bytes are padding; a chunk without bytes behind its tag
        Wav w(wav({rb::fmt_pcm(2, 44100, 16), rb::id3(joined(tag, Bytes(8))), data()}));
        CHECK(infos_about(plan_for(w, set(Field::Title, "New")).plan) == 0);
        Wav none(wav({rb::fmt_pcm(2, 44100, 16), rb::id3(tag), data()}));
        CHECK(infos_about(plan_for(none, set(Field::Title, "New")).plan) == 0);
    }
}

// A tag of ID3v2.3 text frames (encoding 0) and COMM / USLT frames (encoding 0, a language, no description), in the order given.
static Bytes g2_tag(const std::vector<std::tuple<std::string, std::string, std::string>>& frames) {   // id, language, text
    namespace ib = writecheck::ib;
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

TEST_CASE("wav plan: \"\" on a field the primary holds in more frames gives one warning naming it, under every policy; the bytes of the serializer stay (G2)", "[wavplan][id3]") {
    namespace ib = writecheck::ib;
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
    const ConfigValues policies[] = {ConfigValues(), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_LEAVE), with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE)};
    const auto fmt = [] { return rb::fmt_pcm(2, 44100, 16); };
    for (const Case& c : cases) {
        for (const ConfigValues& policy : policies) {
            for (const bool front : {false, true}) {
                CAPTURE(c.name, front);
                const Bytes tag = g2_tag(c.frames);
                Wav w(front ? front_form(tag, {fmt(), data()}) : wav({fmt(), rb::id3(tag), data()}));
                const Result r = plan_for(w, set(c.field, ""), policy);
                CHECK(field_values(Wav(r.file).model(), c.field) == std::vector<std::string>{c.field == Field::Title ? "Second" : "Other"});
                CHECK(warnings_about(r.plan, c.name) == 1);
                CHECK(has_warning(r.plan, "holds another frame of"));
                check_verified(w, r.plan);
            }
        }
    }
    {   // the bytes of the frames are those the serializer wrote before: the first TIT2 empty, the second as it was
        Wav w(wav({fmt(), rb::id3(g2_tag({{"TIT2", "", "First"}, {"TIT2", "", "Second"}})), data()}));
        const Result r = plan_for(w, set(Field::Title, ""));
        Bytes expected;
        ib::put(expected, ib::frame("TIT2", ib::b({1, 0xFF, 0xFE}), 0, 3));
        Bytes second = ib::b({0});
        ib::put(second, ib::text("Second"));
        ib::put(expected, ib::frame("TIT2", second, 0, 3));
        CHECK(std::search(r.file.begin(), r.file.end(), expected.begin(), expected.end()) != r.file.end());
    }
    {   // one frame, or a removal: no such warning
        Wav w(wav({fmt(), rb::id3(g2_tag({{"TIT2", "", "Only"}})), data()}));
        const Result r = plan_for(w, set(Field::Title, ""));
        CHECK(field_values(Wav(r.file).model(), Field::Title).empty());
        CHECK(warnings_about(r.plan, "Title") == 0);
        Wav two(wav({fmt(), rb::id3(g2_tag({{"TIT2", "", "A"}, {"TIT2", "", "B"}})), data()}));
        const Result removed = plan_for(two, removal_of(Field::Title));
        CHECK(field_values(Wav(removed.file).model(), Field::Title).empty());
        CHECK(warnings_about(removed.plan, "Title") == 0);
    }
}

TEST_CASE("wav plan: a new id3 chunk that would hold no frame is not created (M-b)", "[wavplan][id3]") {
    Bytes v1 = writecheck::id3v1_tag("", "", 0, 255);
    std::fill(v1.begin() + 63, v1.begin() + 125, std::byte{0});
    const std::string album = "\x80uro";
    for (size_t i = 0; i < album.size(); ++i) v1[63 + i] = static_cast<std::byte>(album[i]);
    ConfigValues c = with_int(AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_REMOVE);
    c.assign_int(AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_LATIN1);
    c.validate();
    Wav w(cat({wav({rb::fmt_pcm(2, 44100, 16), rb::cset(28591), data()}), v1}));   // neither INFO nor the chunk can hold the euro sign
    const Result r = plan_for(w, removal_of(Field::Title), c);
    CHECK(find(r.form, "id3 ") == nullptr);
    CHECK(r.file.size() <= w.bytes().size());
    CHECK(warnings_about(r.plan, "Album") == 1);
    check_verified(w, r.plan);
}
