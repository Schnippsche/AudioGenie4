// SPDX-License-Identifier: LGPL-2.1-or-later
// M4 Task 2: the FLAC planner.  The new file is the plan applied to the original; its chain is parsed by the fixture's own parser (RFC 9639 8.1).
#include "catch2/catch_amalgamated.hpp"

#include "config/values.hpp"
#include "session/edit_set.hpp"
#include "support/flac_write_checks.hpp"
#include "write/flac_plan.hpp"
#include "write/verify_plan.hpp"

using namespace ag4;
using namespace flacwrite;

namespace {

EditSet set(Field f, const std::string& v) {
    EditSet e;
    e.set(f, v);
    return e;
}

struct Result {
    WritePlan plan;
    Bytes file;
    Chain chain;
};

Result plan_for(const Flac& f, const EditSet& e, const ConfigValues& c = ConfigValues()) {
    const MemorySource src = f.source();
    Result r;
    r.plan = plan_flac_save(f.model(), src, e, c);
    r.file = apply_plan(r.plan, f.bytes());
    r.chain = parse_chain(r.file);
    return r;
}

ConfigValues with_int(int32_t option, int64_t v) {
    ConfigValues c;
    c.assign_int(option, v);
    c.validate();
    return c;
}

// MaxPadding must not be below any default padding option (ConfigValues::validate), so those are lowered with it.
ConfigValues with_max_padding(int64_t v) {
    ConfigValues c;
    for (const int32_t id : {AG4_OPT_PADDING_ID3V2, AG4_OPT_PADDING_MP4, AG4_OPT_PADDING_FLAC, AG4_OPT_PADDING_ASF, AG4_OPT_PADDING_OPUS_TAGS, AG4_OPT_PADDING_RIFF}) c.assign_int(id, std::min<int64_t>(v, 100));
    c.assign_int(AG4_OPT_MAX_PADDING, v);
    c.validate();
    return c;
}

Bytes frames_of(const Bytes& file) { return Bytes(file.begin() + static_cast<size_t>(parse_chain(file).audio_start), file.end()); }

void check_verified(const Flac& f, const WritePlan& plan) {
    AudioRanges audio = f.model().audio_ranges;
    audio.exact = true;
    verify_plan(plan, f.model(), audio, Limits());   // throws Failure on a plan that loses a byte or touches the audio
}

}  // namespace

TEST_CASE("flac plan: a title that fits goes in place into the padding; the frames and every other block are untouched", "[flacplan]") {
    Flac f(flac_stream({fb::vorbis_comment("v", {"TITLE=Old"}), fb::padding(200), fb::application("abcd", Bytes(10, std::byte{1}))}));
    const Result r = plan_for(f, set(Field::Title, "New title"));
    CHECK(r.plan.mode == PlanMode::InPlace);
    CHECK(r.file.size() == f.bytes().size());
    CHECK(chain_is_valid(r.chain));
    CHECK(frames_of(r.file) == frames_of(f.bytes()));
    CHECK(payload_of(r.file, r.chain, 2) == payload_of(f.bytes(), parse_chain(f.bytes()), 2));   // APPLICATION
    check_verified(f, r.plan);
}

TEST_CASE("flac plan: a comment that grows beyond comment+padding is a rebuild with PaddingFlac bytes of new padding", "[flacplan]") {
    Flac f(flac_stream({fb::vorbis_comment("v", {"TITLE=Old"}), fb::padding(8)}));
    const Result r = plan_for(f, set(Field::Lyrics, std::string(5000, 'x')), with_int(AG4_OPT_PADDING_FLAC, 777));
    CHECK(r.plan.mode == PlanMode::Rebuild);
    REQUIRE(chain_is_valid(r.chain));
    REQUIRE(r.chain.blocks.back().type == 1);
    CHECK(r.chain.blocks.back().length == 777);
    CHECK(frames_of(r.file) == frames_of(f.bytes()));
    check_verified(f, r.plan);
}

TEST_CASE("flac plan: a comment that shrinks leaves the rest as padding; a gap of 1 to 3 bytes cannot be a padding block and is a rebuild", "[flacplan]") {
    Flac f(flac_stream({fb::vorbis_comment("v", {"TITLE=Old title"})}));   // no padding behind the comment
    // 1 byte shorter: the freed byte cannot hold a block header
    CHECK(plan_for(f, set(Field::Title, "Old titl")).plan.mode == PlanMode::Rebuild);
    // 8 bytes shorter: a padding block of 4 header bytes and 3 payload bytes would fit
    const Result r = plan_for(f, set(Field::Title, "Old"));
    CHECK(r.plan.mode == PlanMode::InPlace);
    CHECK(r.file.size() == f.bytes().size());
    REQUIRE(chain_is_valid(r.chain));
    CHECK(r.chain.blocks.back().type == 1);
}

TEST_CASE("flac plan: padding larger than MaxPadding makes a rebuild", "[flacplan]") {
    Flac f(flac_stream({fb::vorbis_comment("v", {"TITLE=Old"}), fb::padding(5000)}));
    CHECK(plan_for(f, set(Field::Title, "New"), with_max_padding(1000)).plan.mode == PlanMode::Rebuild);
    CHECK(plan_for(f, set(Field::Title, "New"), with_max_padding(10000)).plan.mode == PlanMode::InPlace);
}

TEST_CASE("flac plan: the last flag is on the final block of the new chain in every layout", "[flacplan]") {
    // comment is the last block / comment before a padding that is last / comment in the middle
    for (const std::vector<fb::Block>& blocks :
         {std::vector<fb::Block>{fb::vorbis_comment("v", {"TITLE=T"})},
          std::vector<fb::Block>{fb::vorbis_comment("v", {"TITLE=T"}), fb::padding(100)},
          std::vector<fb::Block>{fb::vorbis_comment("v", {"TITLE=T"}), fb::application("abcd", Bytes(4, std::byte{2}))},
          std::vector<fb::Block>{fb::application("abcd", Bytes(4, std::byte{2})), fb::vorbis_comment("v", {"TITLE=T"}), fb::padding(30), fb::padding(30)}}) {
        Flac f(flac_stream(blocks));
        for (const std::string& value : {std::string("T"), std::string(3000, 'y')}) {
            const Result r = plan_for(f, set(Field::Title, value));
            CHECK(chain_is_valid(r.chain));
            CHECK(frames_of(r.file) == frames_of(f.bytes()));
            check_verified(f, r.plan);
        }
    }
}

TEST_CASE("flac plan: no comment block - it is inserted directly behind STREAMINFO, also when STREAMINFO carries the last flag", "[flacplan]") {
    for (const std::vector<fb::Block>& blocks : {std::vector<fb::Block>{}, std::vector<fb::Block>{fb::padding(500)},
                                                  std::vector<fb::Block>{fb::seektable({fb::placeholder_seek_point()})}}) {
        Flac f(flac_stream(blocks));
        const Result r = plan_for(f, set(Field::Title, "New"));
        REQUIRE(chain_is_valid(r.chain));
        CHECK(r.chain.blocks[1].type == 4);
        CHECK(frames_of(r.file) == frames_of(f.bytes()));
        check_verified(f, r.plan);
    }
}

TEST_CASE("flac plan: removals only on a file without a comment change nothing", "[flacplan]") {
    Flac f(flac_stream({fb::padding(100)}));
    EditSet e;
    e.remove(Field::Title);
    const Result r = plan_for(f, e);
    CHECK(r.file == f.bytes());
}

TEST_CASE("flac plan: InPlaceOnly refuses a comment that fits but would leave more than MaxPadding, with the message of the field path", "[flacplan]") {
    // the comment: 4 + 1 vendor, 4 count, 4 + 9 "TITLE=New" = 22 bytes, 26 with its header; the window: 26 + 4 + 200 = 230 bytes
    Flac f(flac_stream({fb::vorbis_comment("v", {"TITLE=Old"}), fb::padding(200)}));
    ConfigValues c = with_max_padding(100);
    c.assign_int(AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY);
    const MemorySource src = f.source();
    std::string message;
    CHECK(status_of([&] { plan_flac_save(f.model(), src, set(Field::Title, "New"), c); }, &message) == AG4_UNSUPPORTED);
    CHECK(message == "the new Vorbis comment of 26 bytes does not fit the 230 bytes of the comment and its padding: it cannot be written in place");
}

TEST_CASE("flac plan: strategies - AlwaysRebuild always rebuilds, InPlaceOnly refuses a rebuild, an empty edit set is all copies", "[flacplan]") {
    Flac f(flac_stream({fb::vorbis_comment("v", {"TITLE=Old"}), fb::padding(200)}));
    CHECK(plan_for(f, set(Field::Title, "New"), with_int(AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD)).plan.mode == PlanMode::Rebuild);
    const MemorySource src = f.source();
    CHECK(status_of([&] { plan_flac_save(f.model(), src, set(Field::Lyrics, std::string(5000, 'x')), with_int(AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY)); }) ==
          AG4_UNSUPPORTED);
    const Result none = plan_for(f, EditSet());
    CHECK(none.file == f.bytes());
}

TEST_CASE("flac plan: a second comment block, pictures and a seek table stay as they are", "[flacplan]") {
    Flac f(flac_stream({fb::vorbis_comment("v", {"TITLE=Old"}), fb::seektable({fb::placeholder_seek_point()}),
                        fb::picture(3, "image/png", "cover", 1, 1, 24, 0, Bytes(30, std::byte{7})), fb::vorbis_comment("second", {"TITLE=Other"})}));
    const Result r = plan_for(f, set(Field::Title, std::string(400, 'z')));
    CHECK(chain_is_valid(r.chain));
    const Chain before = parse_chain(f.bytes());
    for (uint8_t type : {uint8_t{3}, uint8_t{6}}) CHECK(payload_of(r.file, r.chain, type) == payload_of(f.bytes(), before, type));
    check_verified(f, r.plan);
}

TEST_CASE("flac plan: a damaged comment and a file whose chain has no frames behind it are refused", "[flacplan]") {
    Flac damaged(flac_stream({fb::vorbis_comment("v", {"TITLE=Old"}, 5)}));   // declares 5 fields, has 1
    const MemorySource a = damaged.source();
    CHECK(status_of([&] { plan_flac_save(damaged.model(), a, set(Field::Title, "x"), ConfigValues()); }) == AG4_UNSUPPORTED);

    Bytes no_frames = fb::stream({fb::streaminfo_block(fb::StreamInfo{}), fb::vorbis_comment("v", {"TITLE=Old"})});
    Flac bare(no_frames);
    const MemorySource b = bare.source();
    CHECK(status_of([&] { plan_flac_save(bare.model(), b, set(Field::Title, "x"), ConfigValues()); }) == AG4_UNSUPPORTED);
}

TEST_CASE("flac plan: the written file reads back through the C API", "[flacplan]") {
    Flac f(flac_stream({fb::vorbis_comment("ref", {"TITLE=Old", "YEAR=1999"}), fb::padding(64)}));
    const Result r = plan_for(f, set(Field::Year, "2020"));
    Flac back(r.file);
    const auto field = [&](int32_t id) {
        int32_t needed = 0;
        REQUIRE(ag4_get_field(back.file, id, nullptr, 0, &needed, nullptr) == AG4_OK);
        std::string v(static_cast<size_t>(needed), '\0');
        REQUIRE(ag4_get_field(back.file, id, v.data(), needed, &needed, nullptr) == AG4_OK);
        v.resize(static_cast<size_t>(needed) - 1);   // without the terminator
        return v;
    };
    CHECK(field(AG4_FIELD_YEAR) == "2020");
    CHECK(field(AG4_FIELD_TITLE) == "Old");
}
