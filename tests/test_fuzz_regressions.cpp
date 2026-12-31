// SPDX-License-Identifier: LGPL-2.1-or-later
// The inputs that once made a fuzz target crash (tests/data/fuzz/<target>/), run through the same entry function as the target
// (fuzz/fuzz_common.hpp), so they are checked on every platform of the routine check and not only in the clang build of the fuzzers.  Each
// input is built from synthetic bytes (never a part of a real file) and has a test of its own next to the code it was fixed in.
#include "catch2/catch_amalgamated.hpp"

#include "fuzz_common.hpp"
#include "support/aac_builder.hpp"
#include "support/flac_write_checks.hpp"
#include "support/picture_checks.hpp"
#include "support/riff_builder.hpp"
#include "support/write_checks.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace fs = std::filesystem;

TEST_CASE("fuzz regressions: the comparison of fuzz_write finds every byte that is not the plan applied to the original") {
    std::vector<std::byte> original(32);
    for (size_t i = 0; i < original.size(); ++i) original[i] = static_cast<std::byte>(i + 1);
    const std::vector<ag4::ByteRange> audio = {{8, 8}, {20, 4}};
    ag4::WritePlan plan;
    plan.old_size = original.size();
    plan.steps.push_back(ag4::emit_step(ag4::ByteRange{0, 4}, ag4::RangeKind::Tag, std::vector<std::byte>(6, std::byte{0xEE})));
    plan.steps.push_back(ag4::removed_step(ag4::ByteRange{4, 2}, ag4::RangeKind::Tag, "test"));
    plan.steps.push_back(ag4::copy_step(ag4::ByteRange{6, 26}, ag4::RangeKind::Opaque));
    std::vector<std::byte> saved(original);   // the plan emits 6 bytes for the 6 it replaces, so the size stays 32: only the first 6 bytes change
    std::fill_n(saved.begin(), 6, std::byte{0xEE});

    CHECK_NOTHROW(ag4fuzz::require_saved_as_planned(original, saved, plan, audio));
    for (const size_t at : {size_t{0}, size_t{7}, size_t{10}, size_t{31}}) {   // the new tag, a copied byte, an audio byte, the last byte
        INFO(at);
        std::vector<std::byte> damaged = saved;
        damaged[at] ^= std::byte{1};
        CHECK_THROWS(ag4fuzz::require_saved_as_planned(original, damaged, plan, audio));
    }
    std::vector<std::byte> shorter = saved;
    shorter.pop_back();
    CHECK_THROWS(ag4fuzz::require_saved_as_planned(original, shorter, plan, audio));

    // a plan that emits its own bytes over the audio is found even when the file is what that plan says
    ag4::WritePlan over_audio;
    over_audio.old_size = original.size();
    over_audio.steps.push_back(ag4::copy_step(ag4::ByteRange{0, 8}, ag4::RangeKind::Opaque));
    over_audio.steps.push_back(ag4::emit_step(ag4::ByteRange{8, 8}, ag4::RangeKind::Opaque, std::vector<std::byte>(8, std::byte{0xEE})));
    over_audio.steps.push_back(ag4::copy_step(ag4::ByteRange{16, 16}, ag4::RangeKind::Opaque));
    std::vector<std::byte> as_that_plan_says(original);
    std::fill(as_that_plan_says.begin() + 8, as_that_plan_says.begin() + 16, std::byte{0xEE});
    CHECK_THROWS(ag4fuzz::require_saved_as_planned(original, as_that_plan_says, over_audio, audio));
}

TEST_CASE("fuzz regressions: every stored input runs through its target without a crash") {
    const std::map<std::string, void (*)(ag4fuzz::Bytes)> targets = {
        {"fuzz_open", &ag4fuzz::fuzz_open},       {"fuzz_mpeg", &ag4fuzz::fuzz_mpeg},
        {"fuzz_id3v2", &ag4fuzz::fuzz_id3v2},     {"fuzz_ape", &ag4fuzz::fuzz_ape},
        {"fuzz_id3v1_lyrics3", &ag4fuzz::fuzz_id3v1_lyrics3}, {"fuzz_inflate", &ag4fuzz::fuzz_inflate},
        {"fuzz_image_info", &ag4fuzz::fuzz_image_info},       {"fuzz_text", &ag4fuzz::fuzz_text},
        {"fuzz_wav", &ag4fuzz::fuzz_wav},         {"fuzz_aiff", &ag4fuzz::fuzz_aiff},
        {"fuzz_riff_tags", &ag4fuzz::fuzz_riff_tags},
        {"fuzz_flac", &ag4fuzz::fuzz_flac},       {"fuzz_vorbis_comment", &ag4fuzz::fuzz_vorbis_comment},
        {"fuzz_flac_picture", &ag4fuzz::fuzz_flac_picture},   {"fuzz_flac_frame", &ag4fuzz::fuzz_flac_frame},
        {"fuzz_mp4", &ag4fuzz::fuzz_mp4},         {"fuzz_mp4_meta", &ag4fuzz::fuzz_mp4_meta},
        {"fuzz_mp4_codec", &ag4fuzz::fuzz_mp4_codec},
        {"fuzz_asf", &ag4fuzz::fuzz_asf}, {"fuzz_asf_attributes", &ag4fuzz::fuzz_asf_attributes},
        {"fuzz_asf_object", &ag4fuzz::fuzz_asf_object},
        {"fuzz_ape_audio", &ag4fuzz::fuzz_ape_audio},
        {"fuzz_wavpack", &ag4fuzz::fuzz_wavpack},
        {"fuzz_ogg", &ag4fuzz::fuzz_ogg},
        {"fuzz_aac", &ag4fuzz::fuzz_aac},
        {"fuzz_config", &ag4fuzz::fuzz_config},
        {"fuzz_write", &ag4fuzz::fuzz_write},
    };
    const fs::path root = fs::path(AG4_TEST_DATA_DIR) / "fuzz";
    int inputs = 0;
    for (const auto& dir : fs::directory_iterator(root)) {
        const std::string target = dir.path().filename().string();
        INFO(target);
        REQUIRE(targets.count(target) == 1);   // a directory per target
        for (const auto& file : fs::directory_iterator(dir.path())) {
            INFO(file.path().filename().string());
            std::ifstream in(file.path(), std::ios::binary);
            std::vector<char> c((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            targets.at(target)(ag4fuzz::bytes_of(reinterpret_cast<const uint8_t*>(c.data()), c.size()));
            ++inputs;
        }
    }
    CHECK(inputs > 0);
}

// Step 5 (plan 2026-11-13-tag-level-pictures.md, Task 5 Step 3): bit 6 of byte 2 adds the fuzz picture and bit 7 removes the first picture item, only in the
// tags where the C API makes such a change (P5, P8, P13), so that the planners never see a set the API cannot make.
TEST_CASE("fuzz regressions: make_tag_edits makes the picture changes of byte 2 only where the API makes them") {
    using ag4fuzz::make_tag_edits;
    const auto model_of = [](const std::vector<std::byte>& bytes, const char* extension) {
        const ag4::MemorySource src{std::span<const std::byte>(bytes)};
        return ag4::read_model(src, extension, ag4::ConfigValues(), false);
    };
    const auto index_of = [](const ag4::FileModel& m, ag4::TagType type) {
        for (size_t i = 0; i < m.tags.size(); ++i)
            if (m.tags[i].type == type) return static_cast<uint8_t>(i);
        FAIL("no tag of the type");
        return uint8_t{0};
    };
    // the changes of the set as (tag type, op, key), new tags with their type
    const auto changes_of = [](const ag4::FileModel& m, const ag4::TagEdits& e) {
        std::vector<std::tuple<ag4::TagType, ag4::ItemOp, std::string>> out;
        for (const ag4::TagEdit& t : e.tags()) {
            ag4::TagType type = t.new_type;
            for (const ag4::TagInstance& i : m.tags)
                if (i.id == t.tag_id) type = i.type;
            for (const ag4::TagChange& c : t.changes)
                if (const auto* item = std::get_if<ag4::ItemChange>(&c)) out.emplace_back(type, item->op, item->key);
        }
        return out;
    };
    using C = std::vector<std::tuple<ag4::TagType, ag4::ItemOp, std::string>>;
    const std::vector<std::byte> png = pictest::image("rgb.png");
    {   // an MPEG audio file: the ID3v2 tag with an APIC "x"
        const auto m = model_of(writecheck::mb::cat({pictest::id3v2_tag_with(400, "T", "A", 3, {pictest::apic_frame(3, "image/png", 3, "x", png)}), writecheck::audio_10000()}), "mp3");
        const uint8_t v2 = index_of(m, ag4::TagType::Id3v2_3);
        CHECK(changes_of(m, make_tag_edits(m, 0, v2, 0x40)) == C{{ag4::TagType::Id3v2_3, ag4::ItemOp::AddPicture, "APIC"}});
        CHECK(changes_of(m, make_tag_edits(m, 0, v2, 0x80)) == C{{ag4::TagType::Id3v2_3, ag4::ItemOp::Remove, ""}});
        CHECK(changes_of(m, make_tag_edits(m, 0x80, v2, 0x40)) ==
              C{{ag4::TagType::Id3v2_3, ag4::ItemOp::AddPicture, "APIC"}, {ag4::TagType::Ape2, ag4::ItemOp::AddPicture, "Cover Art (Front)"}});   // and a new APE tag
        CHECK(changes_of(m, make_tag_edits(m, 0, v2, 0x38)).empty());   // make_tag_edits does not read bits 3 to 5 (fuzz_write gives them to the FLAC routes of step 6)
    }
    {   // P8: the ID3v2 tag holds an APIC "fuzz", so no second one
        const auto m = model_of(writecheck::mb::cat({pictest::id3v2_tag_with(400, "T", "A", 3, {pictest::apic_frame(3, "image/png", 3, "fuzz", png)}), writecheck::audio_10000()}), "mp3");
        CHECK(changes_of(m, make_tag_edits(m, 0, index_of(m, ag4::TagType::Id3v2_3), 0x40)).empty());
    }
    {   // a FLAC file with a run of two PICTURE blocks: an add into it, the removal of its first block; without a run: a new run (P13)
        const auto m = model_of(flacwrite::flac_stream({pictest::flac_picture_block(3, "a", "rgb.png"), pictest::flac_picture_block(4, "b", "grey.png")}), "flac");
        const uint8_t run = index_of(m, ag4::TagType::FlacPictures);
        CHECK(changes_of(m, make_tag_edits(m, 0, run, 0x40)) == C{{ag4::TagType::FlacPictures, ag4::ItemOp::AddPicture, "PICTURE"}});
        CHECK(changes_of(m, make_tag_edits(m, 0, run, 0x80)) == C{{ag4::TagType::FlacPictures, ag4::ItemOp::Remove, ""}});
        CHECK(changes_of(m, make_tag_edits(m, 0x04, run, 0x80)) == C{{ag4::TagType::FlacPictures, ag4::ItemOp::Remove, ""}, {ag4::TagType::FlacPictures, ag4::ItemOp::Remove, ""}});
        const auto bare = model_of(flacwrite::flac_stream({testsupport::flacb::vorbis_comment("ref", {"TITLE=t"})}), "flac");
        CHECK(changes_of(bare, make_tag_edits(bare, 0, 0, 0x40)) == C{{ag4::TagType::FlacPictures, ag4::ItemOp::AddPicture, "PICTURE"}});   // the comment takes none (O6)
    }
    {   // a WAV file: the ID3v2 tag in front of the form takes a picture (A3), and so does the id3 chunk
        namespace rb = testsupport::riffb;
        const std::vector<std::byte> tag = pictest::id3v2_tag_with(300, "T", "A", 3, {});
        const auto m = model_of(writecheck::mb::cat({tag, rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::data(rb::pcm_payload(10, 2, 16)), rb::id3(tag)})}), "wav");
        CHECK(changes_of(m, make_tag_edits(m, 0, index_of(m, ag4::TagType::Id3v2_3), 0x40)) == C{{ag4::TagType::Id3v2_3, ag4::ItemOp::AddPicture, "APIC"}});
        CHECK(changes_of(m, make_tag_edits(m, 0, index_of(m, ag4::TagType::Id3v2InContainer), 0x40)) == C{{ag4::TagType::Id3v2InContainer, ag4::ItemOp::AddPicture, "APIC"}});
    }
}

// Step 6 (plan 2026-11-14-set-field-as-client.md, 6a.4): the mixed FLAC route of fuzz_write.  Bits 3-4 of byte 2 put the field calls in front of the calls per
// tag (1), behind them (2) or around them (3, two segments); every change per tag carries its sequence number (TagEdits::append, as in the C API), without
// which the resolver refuses the set with Internal.  The later call wins: the per-tag Title "Title" against the field Title "Field title".
TEST_CASE("fuzz regressions: the mixed FLAC route places the field calls by bits 3-4 of byte 2, and the later call wins") {
    namespace fbl = testsupport::flacb;
    const std::vector<std::byte> file = flacwrite::flac_stream({fbl::vorbis_comment("ref", {"TITLE=Old", "ALBUM=Old album"}), fbl::padding(300)});
    const ag4::MemorySource src{std::span<const std::byte>(file)};
    const ag4::ConfigValues config;
    const ag4::FileModel m = ag4::read_model(src, "flac", config, false);
    uint8_t comment = 0;
    for (size_t i = 0; i < m.tags.size(); ++i)
        if (m.tags[i].type == ag4::TagType::VorbisComment) comment = static_cast<uint8_t>(i);
    const auto comment_bytes = [&](const ag4::TagEdits& e) {
        const ag4::WritePlan plan = ag4::plan_flac_tags(m, src, e, config);
        std::string out;
        for (const ag4::Step& st : plan.steps)
            if (st.kind == ag4::StepKind::Emit) out.append(reinterpret_cast<const char*>(st.bytes.data()), st.bytes.size());
        return out;
    };
    // byte 0: 0x03 sets the Title and AG4TEST per tag and the Title and the Artist by field calls
    for (unsigned place = 1; place <= 3; ++place) {
        INFO("place " << place);
        const ag4::TagEdits e = ag4fuzz::make_mixed_flac_edits(m, 0x03, comment, static_cast<uint8_t>(place << 3));
        REQUIRE(e.tags().size() == 1);
        const ag4::TagEdit& t = e.tags()[0];
        REQUIRE(t.changes.size() == 2);
        REQUIRE(t.seqs.size() == 2);
        const uint64_t first = t.seqs.front(), last = t.seqs.back();
        const std::vector<ag4::FieldSegment>& segs = e.segments();
        if (place == 1) {
            REQUIRE(segs.size() == 1);
            CHECK(segs[0].seq < first);
            CHECK(segs[0].edits.edits().size() == 2);
        } else if (place == 2) {
            REQUIRE(segs.size() == 1);
            CHECK(segs[0].seq > last);
        } else {
            REQUIRE(segs.size() == 2);
            CHECK(segs[0].seq < first);
            CHECK(segs[1].seq > last);
            CHECK(segs[0].edits.find(ag4::Field::Title) != nullptr);   // the first half: the Title
            CHECK(segs[1].edits.find(ag4::Field::Artist) != nullptr);
        }
        const std::string bytes = comment_bytes(e);
        const bool field_wins = place == 2;   // the field Title comes after the per-tag Title only at place 2 (at place 3 it is in the first half)
        CHECK((bytes.find("TITLE=Field title") != std::string::npos) == field_wins);
        CHECK((bytes.find("TITLE=Title") != std::string::npos) == !field_wins);
        CHECK(bytes.find("AG4TEST=value") != std::string::npos);
    }
    // bit 5: Date and TrackTotal among the field calls
    const ag4::TagEdits dated = ag4fuzz::make_mixed_flac_edits(m, 0x00, comment, 0x10 | 0x20);
    REQUIRE(dated.segments().size() == 1);
    CHECK(dated.segments()[0].edits.find(ag4::Field::Date) != nullptr);
    CHECK(dated.segments()[0].edits.find(ag4::Field::TrackTotal) != nullptr);
    // fuzz_write takes the mixed route and the field route on this file without a finding
    for (const uint8_t b2 : {uint8_t{0x08}, uint8_t{0x10}, uint8_t{0x18}, uint8_t{0x38}}) {
        for (const uint8_t b5 : {uint8_t{0x03}, uint8_t{0x07}}) {   // bits 2-3 of byte 5 clear: the per-tag route; bit 2 set: the field route
            INFO("byte 2 " << int(b2) << " byte 5 " << int(b5));
            std::vector<std::byte> in = {std::byte{0x03}, std::byte{comment}, std::byte{b2}, std::byte{0}, std::byte{4}, std::byte{b5}, std::byte{0}, std::byte{0}};
            in.insert(in.end(), file.begin(), file.end());
            CHECK_NOTHROW(ag4fuzz::fuzz_write(std::span<const std::byte>(in)));
        }
    }
}

// Step 6 (6b.4): the mixed route and the field route of fuzz_write for MPEG audio files.  The field Title goes into the primary ID3v2 tag and, under
// SyncExisting, into the ID3v1 tag; the later call wins against the per-tag Title of the ID3v2 tag.  Bits 3-5 of byte 2 at 0x38 keep the per-tag route.
TEST_CASE("fuzz regressions: the mixed MPEG route places the field calls by bits 3-4 of byte 2, and the later call wins") {
    const std::vector<std::byte> file = writecheck::mb::cat({writecheck::id3v2_tag(1024, "Old title", "Old artist", 3), writecheck::audio_10000(), writecheck::id3v1_tag()});
    const ag4::MemorySource src{std::span<const std::byte>(file)};
    ag4::ConfigValues config;
    config.assign_int(AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_LATIN1);   // the values readable in the bytes
    config.validate();
    const ag4::FileModel m = ag4::read_model(src, "mp3", config, false);
    uint8_t v2 = 0;
    for (size_t i = 0; i < m.tags.size(); ++i)
        if (m.tags[i].type == ag4::TagType::Id3v2_3) v2 = static_cast<uint8_t>(i);
    const auto emitted = [&](const ag4::TagEdits& e) {
        const ag4::WritePlan plan = ag4::plan_mpeg_tags(m, src, e, config);
        std::string out;
        for (const ag4::Step& st : plan.steps)
            if (st.kind == ag4::StepKind::Emit) out.append(reinterpret_cast<const char*>(st.bytes.data()), st.bytes.size());
        return out;
    };
    for (unsigned place = 1; place <= 3; ++place) {
        INFO("place " << place);
        const ag4::TagEdits e = ag4fuzz::make_mixed_flac_edits(m, 0x01, v2, static_cast<uint8_t>(place << 3));
        REQUIRE(e.tags().size() == 1);
        REQUIRE(e.segments().size() == 1);   // one field call: place 3 puts it in front
        const std::string bytes = emitted(e);
        const bool field_wins = place == 2;   // the ID3v1 sync holds the field Title in every place

        const size_t v1 = bytes.rfind("TAG");
        REQUIRE(v1 != std::string::npos);
        CHECK(bytes.substr(v1 + 3, 11) == "Field title");
        CHECK((bytes.substr(0, v1).find("Field title") != std::string::npos) == field_wins);   // the ID3v2 tag: the later call
    }
    for (const uint8_t b2 : {uint8_t{0x08}, uint8_t{0x10}, uint8_t{0x18}, uint8_t{0x28}, uint8_t{0x38}}) {
        for (const uint8_t b5 : {uint8_t{0x03}, uint8_t{0x07}}) {   // bits 2-3 of byte 5 clear: the per-tag route; bit 2 set: the field route
            INFO("byte 2 " << int(b2) << " byte 5 " << int(b5));
            std::vector<std::byte> in = {std::byte{0x03}, std::byte{v2}, std::byte{b2}, std::byte{0}, std::byte{4}, std::byte{b5}, std::byte{0}, std::byte{0}};
            in.insert(in.end(), file.begin(), file.end());
            CHECK_NOTHROW(ag4fuzz::fuzz_write(std::span<const std::byte>(in)));
        }
    }
}

// Step 6 (6c.4): the mixed route and the field route of fuzz_write for WAV files.  The field Title goes into the INFO list (the primary); the later call
// wins against the per-tag Title of the list.
TEST_CASE("fuzz regressions: the mixed WAV route places the field calls by bits 3-4 of byte 2, and the later call wins") {
    namespace rb = testsupport::riffb;
    const std::vector<std::byte> file = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {rb::zstr("INAM", "Old title"), rb::zstr("IART", "Old artist")}),
                                                                  rb::Chunk{"JUNK", std::vector<std::byte>(200), {}}, rb::data(rb::pcm_payload(40, 2, 16))});
    const ag4::MemorySource src{std::span<const std::byte>(file)};
    const ag4::ConfigValues config;
    const ag4::FileModel m = ag4::read_model(src, "wav", config, false);
    uint8_t info = 0;
    for (size_t i = 0; i < m.tags.size(); ++i)
        if (m.tags[i].type == ag4::TagType::RiffInfo) info = static_cast<uint8_t>(i);
    for (unsigned place = 1; place <= 3; ++place) {
        INFO("place " << place);
        const ag4::TagEdits e = ag4fuzz::make_mixed_flac_edits(m, 0x01, info, static_cast<uint8_t>(place << 3));
        REQUIRE(e.tags().size() == 1);
        REQUIRE(e.segments().size() == 1);   // one field call: place 3 puts it in front
        const ag4::WritePlan plan = ag4::plan_wav_tags(m, src, e, config);
        std::string bytes;
        for (const ag4::Step& st : plan.steps)
            if (st.kind == ag4::StepKind::Emit) bytes.append(reinterpret_cast<const char*>(st.bytes.data()), st.bytes.size());
        CHECK((bytes.find("Field title") != std::string::npos) == (place == 2));   // the later call
    }
    for (const uint8_t b2 : {uint8_t{0x08}, uint8_t{0x10}, uint8_t{0x18}, uint8_t{0x28}, uint8_t{0x38}}) {
        for (const uint8_t b5 : {uint8_t{0x03}, uint8_t{0x07}}) {   // bits 2-3 of byte 5 clear: the per-tag route; bit 2 set: the field route
            INFO("byte 2 " << int(b2) << " byte 5 " << int(b5));
            std::vector<std::byte> in = {std::byte{0x03}, std::byte{info}, std::byte{b2}, std::byte{0}, std::byte{4}, std::byte{b5}, std::byte{0}, std::byte{0}};
            in.insert(in.end(), file.begin(), file.end());
            CHECK_NOTHROW(ag4fuzz::fuzz_write(std::span<const std::byte>(in)));
        }
    }
}

// Step 6 (6d.4): the mixed route and the field route of fuzz_write for AIFF files.  The field Title goes into the run (the primary text); the later
// call wins against the per-tag Title of the run.  The field route is walked on a file whose rewritten run would stand directly
// in front of the run behind it (PaddingRiff 0, byte 4 = 0): plan_aiff_save keeps the two apart (6d).
TEST_CASE("fuzz regressions: the mixed AIFF route places the field calls by bits 3-4 of byte 2") {
    namespace rb = testsupport::riffb;
    const std::vector<std::byte> file = rb::file(rb::Form::Aiff, {rb::comm(2, 40, 16, 44100), rb::text("NAME", "abc"), rb::Chunk{"JUNK", std::vector<std::byte>{}, {}},
                                                                  rb::text("ANNO", "old"), rb::ssnd(rb::pcm_payload(40, 2, 16, true, true))});
    const ag4::MemorySource src{std::span<const std::byte>(file)};
    const ag4::ConfigValues config;
    const ag4::FileModel m = ag4::read_model(src, "aiff", config, false);
    uint8_t run = 0;
    for (size_t i = m.tags.size(); i-- > 0;)   // the first run of the file
        if (m.tags[i].type == ag4::TagType::AiffText) run = static_cast<uint8_t>(i);
    for (unsigned place = 1; place <= 3; ++place) {
        INFO("place " << place);
        const ag4::TagEdits e = ag4fuzz::make_mixed_flac_edits(m, 0x01, run, static_cast<uint8_t>(place << 3));
        REQUIRE(e.tags().size() == 1);
        REQUIRE(e.segments().size() == 1);
        const ag4::WritePlan plan = ag4::plan_aiff_tags(m, src, e, config, 0x7C25B080u);
        std::string bytes;
        for (const ag4::Step& st : plan.steps)
            if (st.kind == ag4::StepKind::Emit) bytes.append(reinterpret_cast<const char*>(st.bytes.data()), st.bytes.size());
        CHECK((bytes.find("Field title") != std::string::npos) == (place == 2));   // the later call
    }
    // the field route: Title alone, PaddingRiff 0 (byte 4) and Auto, where the rewritten run would stand directly in front of the run behind it
    for (const uint8_t b2 : {uint8_t{0x08}, uint8_t{0x10}, uint8_t{0x18}, uint8_t{0x28}, uint8_t{0x38}}) {
        for (const uint8_t b5 : {uint8_t{0x03}, uint8_t{0x07}}) {   // bits 2-3 of byte 5 clear: the per-tag route; bit 2 set: the field route
            INFO("byte 2 " << int(b2) << " byte 5 " << int(b5));
            std::vector<std::byte> in = {std::byte{0x01}, std::byte{run}, std::byte{b2}, std::byte{0}, std::byte{0}, std::byte{b5}, std::byte{0}, std::byte{0}};
            in.insert(in.end(), file.begin(), file.end());
            CHECK_NOTHROW(ag4fuzz::fuzz_write(std::span<const std::byte>(in)));
        }
    }
}

TEST_CASE("fuzz_write: make_tag_edits makes one new ID3v2 tag, as the API does", "[fuzz]") {
    for (const ag4::Container c : {ag4::Container::MpegAudio, ag4::Container::WavPack, ag4::Container::AacAdts}) {
        ag4::FileModel model;
        model.format.container = c;
        const ag4::TagEdits e = ag4fuzz::make_tag_edits(model, 0x30, 0);
        CHECK(std::count_if(e.tags().begin(), e.tags().end(), [](const ag4::TagEdit& t) { return ag4::is_id3v2(t.new_type); }) == 1);
    }
}

TEST_CASE("fuzz_write: a raw AAC stream is found behind ID3v2, APE and junk", "[fuzz]") {
    namespace aacb = testsupport::aacb;
    static const aacb::Params with_adif = [] {   // made once, apart from the loop: a false -Warray-bounds of GCC 15 at -O3
        aacb::Params p;
        p.adif.emplace();
        return p;
    }();
    for (const bool adif : {false, true})
        for (const size_t junk : {size_t{0}, size_t{50}}) {
            aacb::Params p = adif ? with_adif : aacb::Params();
            p.front = {aacb::TagSpec::id3v2(4), aacb::TagSpec::ape()};
            p.gap_junk = junk;
            CHECK(ag4fuzz::raw_aac_begins(aacb::build(p).bytes));
        }
    CHECK_FALSE(ag4fuzz::raw_aac_begins(writecheck::audio_10000()));
}

TEST_CASE("fuzz regressions: bits 6 and 7 of byte 3 make the calls the caller decides (A5 to A9, B1) on the per-tag route") {
    namespace wc = writecheck;
    namespace mb = wc::mb;
    namespace fb = testsupport::flacb;
    struct File {
        const char* name;
        const char* extension;
        std::vector<std::byte> bytes;
        std::vector<std::string> keys;   // of the item changes with bit 6 (every call), in order
    };
    const std::vector<std::string> v2 = {"APIC", "APIC", "APIC", "TIT2"}, ape = {"Cover Art (Back)", "Cover Art (Icon)", "AG4Empty", "", "AG4Data"};
    const std::vector<File> files = {
        {"ID3v2 and APE", "mp3", mb::cat({wc::id3v2_tag(1000), wc::audio_10000(), wc::ape_tag("Title", "Old")}), v2},
        {"APE", "mp3", mb::cat({wc::audio_10000(), wc::ape_tag("Title", "Old")}), ape},
        {"FLAC", "flac", flacwrite::flac_stream({fb::vorbis_comment("ref", {"TITLE=Old"}), pictest::flac_picture_block(3, "a", "grey.png")}),
         {"METADATA_BLOCK_PICTURE", "PICTURE", "PICTURE"}},
    };
    for (const File& f : files) {
        INFO(f.name);
        const ag4::MemorySource src{std::span<const std::byte>(f.bytes)};
        const ag4::ConfigValues config;
        const ag4::FileModel m = ag4::read_model(src, f.extension, config, false);
        ag4::TagEdits e;
        ag4fuzz::add_caller_decides(m, e, 0, true);
        std::vector<std::string> keys;
        for (const ag4::TagEdit& t : e.tags())
            for (const ag4::TagChange& c : t.changes)
                if (const auto* i = std::get_if<ag4::ItemChange>(&c)) keys.push_back(i->key);
        for (const std::string& k : f.keys) CHECK(std::count(keys.begin(), keys.end(), k) >= std::count(f.keys.begin(), f.keys.end(), k));
        for (const uint8_t b0 : {uint8_t{0}, uint8_t{0x40}, uint8_t{0x90}})
            for (const uint8_t b1 : {uint8_t{0}, uint8_t{1}, uint8_t{0x10}, uint8_t{0x81}})
                for (const uint8_t b3 : {uint8_t{0x40}, uint8_t{0x80}, uint8_t{0xC0}}) {
                    INFO("byte 0 " << int(b0) << " byte 1 " << int(b1) << " byte 3 " << int(b3));
                    std::vector<std::byte> in = {std::byte{b0}, std::byte{b1}, std::byte{0}, std::byte{b3}, std::byte{8}, std::byte{3}, std::byte{0}, std::byte{0}};
                    in.insert(in.end(), f.bytes.begin(), f.bytes.end());
                    CHECK_NOTHROW(ag4fuzz::fuzz_write(std::span<const std::byte>(in)));
                }
    }
    // a new APE v1 tag where no APE tag stays
    const std::vector<std::byte> plain = wc::audio_10000();
    const ag4::MemorySource src{std::span<const std::byte>(plain)};
    const ag4::FileModel m = ag4::read_model(src, "mp3", ag4::ConfigValues(), false);
    ag4::TagEdits e;
    ag4fuzz::add_new_ape1(m, e);
    REQUIRE(e.tags().size() == 1);
    CHECK(e.tags().front().new_type == ag4::TagType::Ape1);
}

TEST_CASE("fuzz regressions: bit 7 of byte 3 makes new tags around a FLAC stream and behind a form (A2) on the per-tag route") {
    namespace wc = writecheck;
    namespace mb = wc::mb;
    namespace fb = testsupport::flacb;
    namespace rb = testsupport::riffb;
    using ag4::TagType;
    const std::vector<std::byte> flac = flacwrite::flac_stream({fb::vorbis_comment("ref", {"TITLE=Old"})});
    const std::vector<std::byte> wav = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::data(rb::pcm_payload(100, 2, 16))});
    const std::vector<std::byte> aiff = rb::file(rb::Form::Aiff, {rb::comm(2, 100, 16, 44100), rb::ssnd(rb::pcm_payload(100, 2, 16, true, true))});
    struct File {
        const char* extension;
        std::vector<std::byte> bytes;
        uint8_t types;
        std::vector<TagType> made;
    };
    const std::vector<File> files = {
        {"flac", flac, 0, {TagType::Id3v1, TagType::Ape2, TagType::Id3v2_3}},
        {"flac", mb::cat({flac, wc::id3v1_tag()}), 0x15, {TagType::Ape1, TagType::Id3v2_4}},   // no second ID3v1 tag
        {"wav", wav, 0, {TagType::Id3v1, TagType::Ape2}},                                       // the ID3v2 types mean the chunk
        {"aiff", aiff, 0x3F, {TagType::Id3v1, TagType::Ape2}},                                  // one APE tag
    };
    for (const File& f : files) {
        INFO(f.extension << " types " << int(f.types));
        const ag4::MemorySource src{std::span<const std::byte>(f.bytes)};
        const ag4::FileModel m = ag4::read_model(src, f.extension, ag4::ConfigValues(), false);
        ag4::TagEdits e;
        ag4fuzz::add_new_outer_tags(m, e, f.types, false);
        std::vector<TagType> made;
        for (const ag4::TagEdit& t : e.tags()) made.push_back(t.new_type);
        CHECK(made == f.made);
        for (const uint8_t b0 : {uint8_t{0}, uint8_t{0x40}, uint8_t{0x90}})
            for (uint8_t types = 0; types < 0x40; ++types) {
                INFO("byte 0 " << int(b0) << " types " << int(types));
                std::vector<std::byte> in = {std::byte{b0}, static_cast<std::byte>(types << 2), std::byte{0x40}, std::byte{0x80}, std::byte{8}, std::byte{3}, std::byte{0}, std::byte{0}};
                in.insert(in.end(), f.bytes.begin(), f.bytes.end());
                CHECK_NOTHROW(ag4fuzz::fuzz_write(std::span<const std::byte>(in)));
            }
    }
}
