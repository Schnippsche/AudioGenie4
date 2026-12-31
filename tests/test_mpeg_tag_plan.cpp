// SPDX-License-Identifier: LGPL-2.1-or-later
// Writing per tag and per item, task 2: the planner of changes per tag as a pure function (removals so far).
#include "catch2/catch_amalgamated.hpp"

#include "config/values.hpp"
#include "session/tag_edits.hpp"
#include "support/write_checks.hpp"
#include "tags/ape_write.hpp"
#include "write/mpeg_tag_plan.hpp"
#include "write/verify_plan.hpp"

#include <algorithm>

using namespace ag4;
using namespace writecheck;

namespace {

const Bytes kV2 = id3v2_tag(4096, "V2 title", "V2 artist");
const Bytes kApe = ape_tag("Title", "Ape title");
const Bytes kV1 = id3v1_tag("V1 title", "V1 artist");

uint64_t tag_id_of(const Mp3& f, TagType type) {
    for (const TagInstance& t : f.model().tags)
        if (t.type == type) return t.id;
    return 0;
}

TagEdits removing(const Mp3& f, std::initializer_list<TagType> types) {
    TagEdits e;
    for (const TagType t : types) {
        REQUIRE(tag_id_of(f, t) != 0);
        e.remove_tag(tag_id_of(f, t));
    }
    return e;
}

WritePlan plan_of(const Mp3& f, const TagEdits& e, const ConfigValues& c = ConfigValues()) {
    const MemorySource src = f.source();
    return plan_mpeg_tags(f.model(), src, e, c);
}

void check_verified(const Mp3& f, const WritePlan& plan) {
    AudioRanges audio = f.model().audio_ranges;
    audio.exact = true;
    verify_plan(plan, f.model(), audio, Limits());
}

}  // namespace

TEST_CASE("mpeg tag plan: removing the APE tag is one Removed step with its reason, the rest is copied", "[tag-plan]") {
    const Mp3 f(mb::cat({kV2, audio_10000(), kApe, kV1}));
    const WritePlan p = plan_of(f, removing(f, {TagType::Ape2}));
    CHECK(accounts_for_every_byte(p));
    int removed = 0;
    for (const Step& s : p.steps)
        if (s.kind == StepKind::Removed) {
            ++removed;
            CHECK(s.reason == "ag4_remove_tag");
            CHECK(s.range == RangeKind::Tag);
            CHECK(s.source.length == kApe.size());
        } else {
            CHECK(s.kind == StepKind::Copy);
        }
    CHECK(removed == 1);
    CHECK(p.mode == PlanMode::Rebuild);
    CHECK(p.warnings.empty());
    CHECK(apply_plan(p, f.bytes()) == mb::cat({kV2, audio_10000(), kV1}));
    check_verified(f, p);
}

TEST_CASE("mpeg tag plan: every tag type goes alone and the plan verifies", "[tag-plan]") {
    const Mp3 f(mb::cat({kV2, audio_10000(), kApe, kV1}));
    CHECK(apply_plan(plan_of(f, removing(f, {TagType::Id3v2_3})), f.bytes()) == mb::cat({audio_10000(), kApe, kV1}));
    CHECK(apply_plan(plan_of(f, removing(f, {TagType::Id3v1})), f.bytes()) == mb::cat({kV2, audio_10000(), kApe}));
    const WritePlan all = plan_of(f, removing(f, {TagType::Id3v2_3, TagType::Ape2, TagType::Id3v1}));
    CHECK(apply_plan(all, f.bytes()) == audio_10000());
    check_verified(f, all);
}

TEST_CASE("mpeg tag plan: an entry without removal copies everything, in place", "[tag-plan]") {
    const Mp3 f(mb::cat({kV2, audio_10000(), kV1}));
    TagEdits e;
    (void)e.of(tag_id_of(f, TagType::Id3v1));
    const WritePlan p = plan_of(f, e);
    CHECK(apply_plan(p, f.bytes()) == f.bytes());
    CHECK(p.mode == PlanMode::InPlace);
}

TEST_CASE("mpeg tag plan: InPlaceOnly refuses a removal, AlwaysRebuild is a rebuild", "[tag-plan]") {
    const Mp3 f(mb::cat({kV2, audio_10000(), kV1}));
    ConfigValues only;
    only.assign_int(AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY);
    only.validate();
    CHECK(status_of([&] { (void)plan_of(f, removing(f, {TagType::Id3v1}), only); }) == AG4_UNSUPPORTED);
    ConfigValues rebuild;
    rebuild.assign_int(AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD);
    rebuild.validate();
    TagEdits copying;
    (void)copying.of(tag_id_of(f, TagType::Id3v1));
    CHECK(plan_of(f, copying).mode == PlanMode::InPlace);   // the same plan without the strategy
    CHECK(plan_of(f, copying, rebuild).mode == PlanMode::Rebuild);
}

TEST_CASE("mpeg tag plan: the ID3v1 tag removed behind a staying Lyrics3 tag warns (N5)", "[tag-plan]") {
    const std::string lyr = "LYRICSBEGINLYR00005hello";
    const std::string size = std::string(6 - std::to_string(lyr.size()).size(), '0') + std::to_string(lyr.size());
    const Bytes lyrics = mb::text(lyr + size + "LYRICS200");
    const Mp3 f(mb::cat({audio_10000(), lyrics, id3v1_tag()}));
    const WritePlan p = plan_of(f, removing(f, {TagType::Id3v1}));
    REQUIRE(p.warnings.size() == 1);
    CHECK(apply_plan(p, f.bytes()) == mb::cat({audio_10000(), lyrics}));
}

TEST_CASE("mpeg tag plan: an entry without changes copies an ID3v2 tag too", "[tag-plan]") {
    const Mp3 f(mb::cat({kV2, audio_10000(), kV1}));
    TagEdits e;
    (void)e.of(tag_id_of(f, TagType::Id3v2_3));
    const WritePlan p = plan_of(f, e);
    CHECK(apply_plan(p, f.bytes()) == f.bytes());
    CHECK(std::all_of(p.steps.begin(), p.steps.end(), [](const Step& s) { return s.kind == StepKind::Copy; }));
}

TEST_CASE("mpeg tag plan: a removed ID3v2 tag and a new one in one save: the new one stands first and the plan verifies", "[tag-plan]") {
    const Mp3 f(mb::cat({kV2, audio_10000(), kV1}));
    TagEdits e = removing(f, {TagType::Id3v2_3});
    const uint64_t provisional = 999999;
    e.add_new(provisional, TagType::Id3v2_4);
    e.of(provisional).changes.emplace_back(FieldEdit{Field::Title, std::string("New")});
    const WritePlan p = plan_of(f, e);
    REQUIRE(p.steps.size() >= 2);
    CHECK(p.steps[0].kind == StepKind::Emit);
    CHECK(p.steps[0].source.offset == 0);
    CHECK(p.steps[0].source.length == 0);
    CHECK(p.steps[1].kind == StepKind::Removed);
    CHECK(p.steps[1].source.length == kV2.size());
    CHECK(accounts_for_every_byte(p));
    CHECK(p.mode == PlanMode::Rebuild);
    const Bytes out = apply_plan(p, f.bytes());
    const Bytes rest = mb::cat({audio_10000(), kV1});
    REQUIRE(out.size() > rest.size());
    CHECK(Bytes(out.end() - static_cast<std::ptrdiff_t>(rest.size()), out.end()) == rest);
    CHECK(out[3] == std::byte{4});
    check_verified(f, p);
}

TEST_CASE("mpeg tag plan: a tag without a frame after the changes is a Removed step with an info", "[tag-plan]") {
    const Mp3 f(mb::cat({kV2, audio_10000()}));
    const uint64_t id = tag_id_of(f, TagType::Id3v2_3);
    TagEdits e;
    e.of(id).changes.emplace_back(FieldEdit{Field::Title, std::nullopt});
    e.of(id).changes.emplace_back(FieldEdit{Field::Artist, std::nullopt});
    const WritePlan p = plan_of(f, e);
    CHECK(apply_plan(p, f.bytes()) == audio_10000());
    CHECK(p.infos.size() == 1);
    check_verified(f, p);
}

// ---- APE tags (plan 2026-11-06-ape-in-mpeg, task 3) ----

namespace {

bool has_info(const WritePlan& p, const std::string& what) { return std::find(p.infos.begin(), p.infos.end(), what) != p.infos.end(); }

TagEdits ape_title(const Mp3& f, const std::string& value) {
    TagEdits e;
    e.of(tag_id_of(f, TagType::Ape2)).changes.emplace_back(FieldEdit{Field::Title, value});
    return e;
}

TagEdits new_ape(const std::string& title, uint64_t provisional = 777777) {
    TagEdits e;
    e.add_new(provisional, TagType::Ape2);
    if (!title.empty()) e.of(provisional).changes.emplace_back(FieldEdit{Field::Title, title});
    return e;
}

Bytes lyrics3v2() {
    const std::string lyr = "LYRICSBEGINLYR00011some lyrics";
    const std::string size = std::string(6 - std::to_string(lyr.size()).size(), '0') + std::to_string(lyr.size());
    return mb::text(lyr + size + "LYRICS200");
}

// The index of the one Emit step of the plan, or the number of steps when there is none or more than one.
size_t the_emit(const WritePlan& p) {
    size_t index = p.steps.size();
    for (size_t i = 0; i < p.steps.size(); ++i)
        if (p.steps[i].kind == StepKind::Emit) {
            if (index != p.steps.size()) return p.steps.size();
            index = i;
        }
    return index;
}

}  // namespace

TEST_CASE("mpeg tag plan: an APE change that leaves the items as they are copies the tag, in place", "[tag-plan]") {
    const Mp3 f(mb::cat({kV2, audio_10000(), kApe, kV1}));
    const WritePlan p = plan_of(f, ape_title(f, "Ape title"));
    CHECK(std::all_of(p.steps.begin(), p.steps.end(), [](const Step& s) { return s.kind == StepKind::Copy; }));
    CHECK(has_info(p, "the changes leave the items of the APE tag as they are: the tag was copied"));
    CHECK(p.mode == PlanMode::InPlace);
    CHECK(apply_plan(p, f.bytes()) == f.bytes());
    check_verified(f, p);
}

TEST_CASE("mpeg tag plan: a changed APE tag is one Emit that supersedes its range", "[tag-plan]") {
    const Mp3 f(mb::cat({kV2, audio_10000(), kApe, kV1}));
    const TagInstance* ape = nullptr;
    for (const TagInstance& t : f.model().tags)
        if (t.type == TagType::Ape2) ape = &t;
    REQUIRE(ape);
    const WritePlan p = plan_of(f, ape_title(f, "New"));
    const size_t at = the_emit(p);
    REQUIRE(at < p.steps.size());
    CHECK(p.steps[at].source.offset == ape->range.offset);
    CHECK(p.steps[at].source.length == ape->range.length);
    CHECK(p.steps[at].range == RangeKind::Tag);
    const MemorySource src = f.source();
    const ApeBuilt built = build_ape_changes(ape, src, {FieldEdit{Field::Title, std::string("New")}}, Limits());
    CHECK(p.steps[at].bytes == finish_ape_tag(built));
    for (size_t i = 0; i < p.steps.size(); ++i)
        if (i != at) CHECK(p.steps[i].kind == StepKind::Copy);
    CHECK(p.mode == PlanMode::Rebuild);
    check_verified(f, p);
    const WritePlan same = plan_of(f, ape_title(f, "Ape_title"));
    CHECK(same.mode == PlanMode::InPlace);
    check_verified(f, same);
}

TEST_CASE("mpeg tag plan: the only item of an APE tag removed is a Removed step with an info", "[tag-plan]") {
    const Mp3 f(mb::cat({kV2, audio_10000(), kApe, kV1}));
    uint64_t item = 0;
    for (const TagInstance& t : f.model().tags)
        if (t.type == TagType::Ape2) {
            REQUIRE(t.items.size() == 1);
            item = t.items[0].id;
        }
    TagEdits e;
    ItemChange c;
    c.op = ItemOp::Remove;
    c.target = item;
    e.of(tag_id_of(f, TagType::Ape2)).changes.emplace_back(c);
    const WritePlan p = plan_of(f, e);
    int removed = 0;
    for (const Step& s : p.steps)
        if (s.kind == StepKind::Removed) {
            ++removed;
            CHECK(s.reason == "the APE tag holds no item after the changes");
            CHECK(s.source.length == kApe.size());
        }
    CHECK(removed == 1);
    CHECK(has_info(p, "the APE tag holds no item after the changes: it was not written"));
    CHECK(apply_plan(p, f.bytes()) == mb::cat({kV2, audio_10000(), kV1}));
    check_verified(f, p);
}

TEST_CASE("mpeg tag plan: a new APE tag stands in front of the Lyrics3 and ID3v1 tags, else at the end", "[tag-plan]") {
    const Bytes lyr = lyrics3v2();
    const std::ptrdiff_t audio_size = static_cast<std::ptrdiff_t>(audio_10000().size());
    {
        const Mp3 f(mb::cat({audio_10000(), kV1}));
        const WritePlan p = plan_of(f, new_ape("New"));
        const size_t at = the_emit(p);
        REQUIRE(at + 1 < p.steps.size());
        CHECK(p.steps[at].source.offset == audio_10000().size());
        CHECK(p.steps[at].source.length == 0);
        CHECK(p.steps[at + 1].kind == StepKind::Copy);
        CHECK(p.steps[at + 1].source.offset == audio_10000().size());
        CHECK(p.mode == PlanMode::Rebuild);
        check_verified(f, p);
    }
    {
        const Mp3 f(mb::cat({audio_10000(), lyr, kV1}));
        const WritePlan p = plan_of(f, new_ape("New"));
        const size_t at = the_emit(p);
        REQUIRE(at < p.steps.size());
        CHECK(p.steps[at].source.offset == audio_10000().size());
        CHECK(p.steps[at].source.length == 0);
        CHECK(p.steps[at + 1].kind == StepKind::Copy);
        check_verified(f, p);
        const Bytes out = apply_plan(p, f.bytes());
        CHECK(Bytes(out.begin(), out.begin() + audio_size) == audio_10000());
        CHECK(Bytes(out.end() - static_cast<std::ptrdiff_t>(lyr.size() + kV1.size()), out.end()) == mb::cat({lyr, kV1}));
    }
    {
        const Mp3 f(audio_10000());
        const WritePlan p = plan_of(f, new_ape("New"));
        const size_t at = the_emit(p);
        REQUIRE(at < p.steps.size());
        CHECK(at == p.steps.size() - 1);
        CHECK(p.steps[at].source.offset == audio_10000().size());
        check_verified(f, p);
    }
    {
        const Mp3 f(audio_10000());
        TagEdits e = new_ape("New");
        e.add_new(888888, TagType::Id3v1);
        e.of(888888).changes.emplace_back(FieldEdit{Field::Title, std::string("V1")});
        const WritePlan p = plan_of(f, e);
        REQUIRE(p.steps.size() >= 3);
        const size_t n = p.steps.size();
        CHECK(p.steps[n - 2].kind == StepKind::Emit);
        CHECK(p.steps[n - 2].bytes[0] == std::byte{'A'});   // "APETAGEX"
        CHECK(p.steps[n - 1].kind == StepKind::Emit);
        CHECK(p.steps[n - 1].bytes.size() == 128);          // the ID3v1 tag
        check_verified(f, p);
    }
}

TEST_CASE("mpeg tag plan: a new APE tag without an item is not written", "[tag-plan]") {
    const Mp3 f(audio_10000());
    const WritePlan p = plan_of(f, new_ape(""));
    CHECK(std::all_of(p.steps.begin(), p.steps.end(), [](const Step& s) { return s.kind == StepKind::Copy; }));
    CHECK(has_info(p, "the new APE tag holds no item: it was not written"));
    CHECK(apply_plan(p, f.bytes()) == f.bytes());
}

TEST_CASE("mpeg tag plan: a new APE tag with InPlaceOnly is Unsupported", "[tag-plan]") {
    const Mp3 f(audio_10000());
    ConfigValues only;
    only.assign_int(AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY);
    only.validate();
    CHECK(status_of([&] { (void)plan_of(f, new_ape("New"), only); }) == AG4_UNSUPPORTED);
}

TEST_CASE("mpeg tag plan: an APE tag removed and a new one in one save: the new one stands behind the old range", "[tag-plan]") {
    const Mp3 f(mb::cat({kV2, audio_10000(), kApe, kV1}));
    TagEdits e = removing(f, {TagType::Ape2});
    e.add_new(777777, TagType::Ape2);
    e.of(777777).changes.emplace_back(FieldEdit{Field::Title, std::string("New")});
    const WritePlan p = plan_of(f, e);
    size_t removed = p.steps.size();
    for (size_t i = 0; i < p.steps.size(); ++i)
        if (p.steps[i].kind == StepKind::Removed) removed = i;
    const size_t emit = the_emit(p);
    REQUIRE(removed < p.steps.size());
    REQUIRE(emit < p.steps.size());
    CHECK(emit == removed + 1);
    CHECK(p.steps[emit].source.offset == p.steps[removed].source.end());
    CHECK(p.steps[emit].source.length == 0);
    CHECK(p.steps[emit + 1].kind == StepKind::Copy);   // the ID3v1 tag
    CHECK(accounts_for_every_byte(p));
    check_verified(f, p);
}

TEST_CASE("mpeg tag plan: two new APE tags, or a new one beside an APE tag that stays, are an internal error (the API refuses both before)", "[tag-plan]") {
    {
        const Mp3 f(audio_10000());
        TagEdits e = new_ape("One", 777777);
        e.add_new(777778, TagType::Ape2);
        e.of(777778).changes.emplace_back(FieldEdit{Field::Title, std::string("Two")});
        CHECK(status_of([&] { (void)plan_of(f, e); }) == AG4_INTERNAL);
    }
    {
        const Mp3 f(mb::cat({kV2, audio_10000(), kApe, kV1}));
        CHECK(status_of([&] { (void)plan_of(f, new_ape("New")); }) == AG4_INTERNAL);
    }
}

// ---- pictures (step 5, plan 2026-11-13-tag-level-pictures, Task 4b): the planner takes an AddPicture through the codecs, and refuses what the API refuses (P18)

namespace {

Bytes hex_bytes(std::string_view s) {
    auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    Bytes out;
    for (size_t i = 0; i + 1 < s.size(); i += 2) out.push_back(static_cast<std::byte>(digit(s[i]) * 16 + digit(s[i + 1])));
    return out;
}

// The APIC frame v23_latin1_front of `id3v2_write_selftest.py --vectors-apic` (ID3v2.3.0 4.15): image/png, type 3, "Front", the PNG signature and the IHDR head.
const char* const kApicFront = "4150494300000022000000696d6167652f706e67000346726f6e740089504e470d0a1a0a0000000d49484452";
// The APE item cover_default_png of `ape_tag_reference.py --vectors`: "Cover Art (Front)", binary, "cover.png", a zero byte, the signature and 8 zero bytes.
const char* const kCoverPng = "1a00000002000000436f76657220417274202846726f6e742900636f7665722e706e670089504e470d0a1a0a0000000000000000";

ItemChange picture_change(uint64_t id, const std::string& key, const std::string& description, const Bytes& data) {
    ItemChange c;
    c.op = ItemOp::AddPicture;
    c.target = id;
    c.key = key;
    c.description = description;
    c.bytes = data;
    c.picture.type = PictureType::FrontCover;
    c.picture.mime = "image/png";
    c.picture.format = ImageFormat::Png;
    return c;
}

ItemChange apic_front(uint64_t id) { return picture_change(id, "APIC", "Front", hex_bytes("89504e470d0a1a0a0000000d49484452")); }

bool holds(const Bytes& file, const Bytes& part) { return std::search(file.begin(), file.end(), part.begin(), part.end()) != file.end(); }

ConfigValues latin1(int32_t strategy = AG4_WRITE_AUTO) {
    ConfigValues c;
    c.assign_int(AG4_OPT_WRITE, strategy);
    c.assign_int(AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_LATIN1);
    c.validate();
    return c;
}

// An APE tag of one text item, version 1000 or 2000, with a header when asked (at the start of a file the reader needs it).
Bytes ape_made(uint32_t version, bool header) {
    Bytes item;
    put_le32(item, 1);
    put_le32(item, 0);
    mb::append(item, mb::text("Title"));
    item.push_back(std::byte{0});
    mb::append(item, mb::text("t"));
    const auto block = [&](uint32_t flags) {
        Bytes b = mb::text("APETAGEX");
        for (const uint32_t v : {version, static_cast<uint32_t>(item.size() + 32), 1u, flags}) put_le32(b, v);
        b.resize(32, std::byte{0});
        return b;
    };
    return header ? mb::cat({block(0xA0000000u), item, block(0x80000000u)}) : mb::cat({item, block(0)});
}

}  // namespace

TEST_CASE("mpeg tag plan: an APIC into a front tag with room is in place, into one without room a rebuild; the frame is the reference's", "[tag-plan][picture]") {
    for (const size_t total : {size_t{4096}, size_t{64}}) {
        INFO(total);
        const Mp3 f(mb::cat({id3v2_tag(total), audio_10000(), kV1}));
        TagEdits e;
        e.of(tag_id_of(f, TagType::Id3v2_3)).changes.emplace_back(apic_front(777777));
        const WritePlan p = plan_of(f, e, latin1());
        CHECK(p.mode == (total == 4096 ? PlanMode::InPlace : PlanMode::Rebuild));
        const Bytes out = apply_plan(p, f.bytes());
        if (total == 4096) CHECK(out.size() == f.bytes().size());
        CHECK(holds(out, hex_bytes(kApicFront)));
        CHECK(slice(out, out.size() - audio_10000().size() - kV1.size(), audio_10000().size() + kV1.size()) == mb::cat({audio_10000(), kV1}));
        const Mp3 back(out);
        REQUIRE(back.model().pictures.size() == 1);
        CHECK(back.model().pictures[0].mime == "image/png");
        CHECK(back.model().pictures[0].description == "Front");
    }
}

TEST_CASE("mpeg tag plan: a cover into an APE tag is the item of the reference behind the items of the tag", "[tag-plan][picture]") {
    const Mp3 f(mb::cat({audio_10000(), kApe}));
    TagEdits e;
    e.of(tag_id_of(f, TagType::Ape2)).changes.emplace_back(picture_change(777777, "Cover Art (Front)", "", hex_bytes("89504e470d0a1a0a0000000000000000")));
    const WritePlan p = plan_of(f, e);
    check_verified(f, p);
    const Bytes out = apply_plan(p, f.bytes());
    CHECK(holds(out, hex_bytes(kCoverPng)));
    const Mp3 back(out);
    REQUIRE(back.model().pictures.size() == 1);
    CHECK(back.model().pictures[0].description == "cover.png");
    CHECK(back.model().pictures[0].type == PictureType::FrontCover);
}

TEST_CASE("mpeg tag plan: what the API refuses about pictures is an internal error here (P18)", "[tag-plan][picture]") {
    const auto status = [](const Mp3& f, const TagEdits& e) { return status_of([&] { (void)plan_of(f, e); }); };
    SECTION("an APE v1 tag (A4 of the APE design); an APE v2 tag at the start takes the picture") {
        for (const bool start : {false, true}) {
            INFO(start);
            const Mp3 f(start ? mb::cat({ape_made(2000, true), audio_10000()}) : mb::cat({audio_10000(), ape_made(1000, false)}));
            const uint64_t ape = tag_id_of(f, start ? TagType::Ape2 : TagType::Ape1);
            REQUIRE(ape != 0);
            TagEdits e;
            e.of(ape).changes.emplace_back(picture_change(777777, "Cover Art (Front)", "", hex_bytes("89504e470d0a1a0a")));
            std::string message;
            CHECK(status_of([&] { (void)plan_of(f, e); }, &message) == (start ? AG4_OK : AG4_INTERNAL));
            CHECK(message == (start ? "" : "a picture in an APE v1 tag"));
        }
    }
    SECTION("an ID3v1 tag, existing and new: a picture is never dropped silently") {
        const Mp3 f(mb::cat({audio_10000(), kV1}));
        TagEdits e;
        e.of(tag_id_of(f, TagType::Id3v1)).changes.emplace_back(apic_front(777777));
        CHECK(status(f, e) == AG4_INTERNAL);
        const Mp3 g(audio_10000());
        TagEdits fresh;
        fresh.add_new(777778, TagType::Id3v1);
        fresh.of(777778).changes.emplace_back(FieldEdit{Field::Title, std::string("t")});
        fresh.of(777778).changes.emplace_back(apic_front(777779));
        CHECK(status(g, fresh) == AG4_INTERNAL);
        ItemChange gone = apic_front(777780);   // a withdrawn one is no picture
        gone.withdrawn = true;
        gone.bytes.clear();
        TagEdits withdrawn;
        withdrawn.of(tag_id_of(f, TagType::Id3v1)).changes.emplace_back(FieldEdit{Field::Title, std::string("t")});
        withdrawn.of(tag_id_of(f, TagType::Id3v1)).changes.emplace_back(gone);
        CHECK(status(f, withdrawn) == AG4_OK);
    }
}
