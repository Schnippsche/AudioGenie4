// SPDX-License-Identifier: LGPL-2.1-or-later
// Writing the tags of raw AAC files (ADTS and ADIF) through the C API (step 7b).  The expected files are those of tools/check/around_audio_reference.py
// (tests/data/around_audio/vectors.txt) or are put together by bytes here; the audio comes from the builder of the reader tests.
#include "catch2/catch_amalgamated.hpp"

#include "session/analyze.hpp"
#include "session/call_context.hpp"
#include "support/aac_builder.hpp"
#include "support/executor_fixture.hpp"
#include "support/picture_checks.hpp"
#include "support/tag_save.hpp"
#include "support/write_checks.hpp"
#include "write/aac_plan.hpp"
#include "write/executor.hpp"

#include <ag4/ag4.h>

#include <string>
#include <vector>

namespace {

namespace aacb = testsupport::aacb;
namespace wc = writecheck;
using namespace tagsave;

// An ADTS stream of 8 frames or an ADIF file, with what `with` puts around it.
Bytes song(bool adif, const std::function<void(aacb::Params&)>& with = {}) {
    aacb::Params p;
    if (adif) p.adif = aacb::Adif{};
    if (with) with(p);
    return aacb::build(p).bytes;
}

Bytes slice(const Bytes& b, size_t from, size_t to) { return Bytes(b.begin() + static_cast<std::ptrdiff_t>(from), b.begin() + static_cast<std::ptrdiff_t>(to)); }

int64_t add(const Handle& h, int32_t type) {
    int64_t id = 0;
    REQUIRE(ag4_add_tag(h.file, type, &id, nullptr) == AG4_OK);
    return id;
}

void set_title(const Handle& h, int64_t tag, const std::string& title) { REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, title.c_str(), nullptr) == AG4_OK); }

int32_t tag_count(const Handle& h) {
    int32_t n = 0;
    REQUIRE(ag4_list_tags(h.file, nullptr, 0, &n, nullptr) == AG4_OK);
    return n;
}

// The 7 bytes of an ADTS header of a frame of `length` bytes, or an ADIF header, and behind it bytes that end in the footer of an APE tag which would begin
// inside that header.
Bytes tag_like_end(bool adif) {
    Bytes head;
    const size_t total = 300;
    if (adif) {
        head = aacb::build_adif_header(aacb::Adif{});
    } else {
        aacb::Header h;
        h.frame_length = static_cast<unsigned>(total);
        head = aacb::encode_header(h);
    }
    Bytes out = head;
    out.resize(total - 32, std::byte{0x21});
    const Bytes tag = pictest::ape_tag_of({});   // the footer alone
    Bytes footer(tag.end() - 32, tag.end());
    const uint32_t size = static_cast<uint32_t>(total - (head.size() - 2));   // from 2 bytes in front of the end of the header
    for (size_t i = 0; i < 4; ++i) footer[12 + i] = static_cast<std::byte>(size >> (8 * i));
    return cat(out, footer);
}

}  // namespace

TEST_CASE("aac: the calls per tag write the files of the reference", "[aac-write][tag-edit]") {
    check_vectors([](const Vector& v) { return v.kind == "adts" || v.kind == "adif"; }, 160);
}

TEST_CASE("aac: ID3v2, APE and ID3v1 can be created, each at its place", "[aac-write][tag-edit]") {
    const bool adif = GENERATE(false, true);
    const int32_t v2 = GENERATE(as<int32_t>{}, AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4);
    const Bytes audio = song(adif);
    const TagFile s(audio, "song.aac");
    set_title(s.h, add(s.h, AG4_TAG_ID3V1), "one");
    set_title(s.h, add(s.h, AG4_TAG_APE2), "ape");
    set_title(s.h, add(s.h, v2), "two");
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(tag_field(s.h, id3v2_of(s.h), AG4_FIELD_TITLE) == "two");
    CHECK(tag_field(s.h, ape_of(s.h), AG4_FIELD_TITLE) == "ape");
    CHECK(tag_field(s.h, tag_of(s.h, {AG4_TAG_ID3V1}), AG4_FIELD_TITLE) == "one");
    const Bytes behind = cat(new_ape_tag(pictest::ape_item("Title", pictest::text_bytes("ape"))), wc::id3v1_tag("one", "", 0, 255));
    const Bytes now = s.contents();
    REQUIRE(now.size() > audio.size() + behind.size());
    CHECK(slice(now, now.size() - behind.size() - audio.size(), now.size() - behind.size()) == audio);
    CHECK(slice(now, now.size() - 128, now.size() - 125) == pictest::text_bytes("TAG"));
    CHECK(slice(now, now.size() - behind.size(), now.size() - 128) == slice(behind, 0, behind.size() - 128));

    int64_t id = 0;
    for (const int32_t type : {AG4_TAG_VORBIS_COMMENT, AG4_TAG_RIFF_INFO}) {
        ag4_error* e = nullptr;
        CHECK(ag4_add_tag(s.h.file, type, &id, &e) == AG4_UNSUPPORTED);
        CHECK(message_of(e) == "a tag of this type cannot be created in a raw AAC file");
    }
    for (const int32_t type : {AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4, AG4_TAG_APE1, AG4_TAG_APE2, AG4_TAG_ID3V1}) CHECK(ag4_add_tag(s.h.file, type, &id, nullptr) == AG4_UNSUPPORTED);
}

TEST_CASE("aac: a new APE v1 tag takes ASCII, no binary item and no picture, and is the one APE tag", "[ape1][aac-write][tag-edit][picture]") {
    const bool adif = GENERATE(false, true);
    const Bytes image = pictest::image(pictest::kImages[0].name);
    const Bytes audio = song(adif);
    const TagFile s(audio, "song.aac");
    int64_t id = 0, other = 0;
    REQUIRE(ag4_add_tag(s.h.file, AG4_TAG_APE1, &id, nullptr) == AG4_OK);
    CHECK(ag4_add_tag(s.h.file, AG4_TAG_APE1, &other, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_add_tag(s.h.file, AG4_TAG_APE2, &other, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_set_tag_field(s.h.file, id, AG4_FIELD_TITLE, "\xC3\x84", nullptr) == AG4_VALUE_NOT_REPRESENTABLE);
    const uint8_t one[1] = {1};
    CHECK(ag4_set_item_bytes(s.h.file, id, "Data", nullptr, one, 1, nullptr, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_add_picture(s.h.file, id, 3, "front", reinterpret_cast<const uint8_t*>(image.data()), static_cast<int32_t>(image.size()), nullptr, nullptr) == AG4_UNSUPPORTED);
    CHECK(s.contents() == audio);
}

TEST_CASE("aac: a picture goes into the tag the caller names, without a warning", "[aac-write][tag-edit][picture]") {
    const bool adif = GENERATE(false, true);
    const int32_t type = GENERATE(as<int32_t>{}, AG4_TAG_ID3V2_3, AG4_TAG_APE2);
    const Bytes image = pictest::image(pictest::kImages[0].name);
    const Bytes audio = song(adif);
    const TagFile s(audio, "song.aac");
    REQUIRE(ag4_add_picture(s.h.file, add(s.h, type), 3, "front", reinterpret_cast<const uint8_t*>(image.data()), static_cast<int32_t>(image.size()), nullptr, nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(messages(s.h).find("warning") == std::string::npos);
    const auto pictures = pictest::read_pictures(s.h.file);
    REQUIRE(pictures.size() == 1);
    const Bytes now = s.contents();
    if (type == AG4_TAG_APE2) CHECK(now == cat(audio, new_ape_tag(pictest::ape_cover_item(3, "front", image))));
    else CHECK(slice(now, now.size() - audio.size(), now.size()) == audio);

    // the tag that takes none says where pictures go
    int64_t v1 = add(s.h, AG4_TAG_ID3V1);
    ag4_error* e = nullptr;
    CHECK(ag4_add_picture(s.h.file, v1, 3, "x", reinterpret_cast<const uint8_t*>(image.data()), static_cast<int32_t>(image.size()), nullptr, &e) == AG4_UNSUPPORTED);
    const std::string message = message_of(e), where = "in a raw AAC file pictures go into an ID3v2 tag or an APE v2 tag";
    REQUIRE(message.size() > where.size());
    CHECK(message.substr(message.size() - where.size()) == where);   // to its end: the tag may stand anywhere
}

TEST_CASE("aac: an ID3v2 tag is written in place, grows, and goes with its last frame", "[aac-write][tag-edit]") {
    const bool adif = GENERATE(false, true);
    const Bytes audio = song(adif);
    const Bytes front = wc::id3v2_tag(400, "Old title", "Old artist");
    const TagFile s(cat(front, audio), "song.aac");
    set_title(s.h, id3v2_of(s.h), "New title");
    ag4_save_report report{};
    report.struct_size = sizeof report;
    REQUIRE(save(s.h, AG4_WRITE_IN_PLACE_ONLY, &report) == AG4_OK);
    CHECK(report.strategy == AG4_SAVE_IN_PLACE);
    CHECK(s.contents().size() == front.size() + audio.size());
    CHECK(tag_field(s.h, id3v2_of(s.h), AG4_FIELD_TITLE) == "New title");
    set_title(s.h, id3v2_of(s.h), std::string(3000, 'x'));
    REQUIRE(save(s.h) == AG4_OK);
    const Bytes grown = s.contents();
    CHECK(slice(grown, grown.size() - audio.size(), grown.size()) == audio);
    REQUIRE(ag4_remove_tag_field(s.h.file, id3v2_of(s.h), AG4_FIELD_TITLE, nullptr) == AG4_OK);
    REQUIRE(ag4_remove_tag_field(s.h.file, id3v2_of(s.h), AG4_FIELD_ARTIST, nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(s.contents() == audio);
}

TEST_CASE("aac: an APE tag at the start is changed where it stands, and removed", "[aac-write][tag-edit]") {
    const bool adif = GENERATE(false, true);
    const TagFile s(song(adif, [](aacb::Params& p) { p.front = {aacb::TagSpec::ape(2000, true)}; }), "song.aac");
    REQUIRE(ape_of(s.h) != 0);
    REQUIRE(ag4_set_tag_field(s.h.file, ape_of(s.h), AG4_FIELD_TITLE, "a title of another length", nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(tag_field(s.h, ape_at(s.h, AG4_TAG_POSITION_START), AG4_FIELD_TITLE) == "a title of another length");
    REQUIRE(ag4_remove_tag(s.h.file, ape_of(s.h), nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(s.contents() == song(adif));
}

TEST_CASE("aac: a damaged APE tag is only removed", "[aac-write][tag-edit]") {
    const bool adif = GENERATE(false, true);
    Bytes damaged = wc::ape_tag("Title", "Old");
    for (size_t i = 0; i < 2; ++i) damaged[i] = std::byte{0xFF};   // the size of the first item leads out of the tag
    const Bytes before = cat(song(adif), damaged);
    const TagFile s(before, "song.aac");
    REQUIRE(ape_of(s.h) != 0);
    CHECK(ag4_set_tag_field(s.h.file, ape_of(s.h), AG4_FIELD_TITLE, "x", nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_remove_tag(s.h.file, ape_of(s.h), nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(s.contents() == song(adif));
}

TEST_CASE("aac: an ID3v1 tag in front of the APE tag is audio (D3): it stays, and a removal that would uncover it is refused", "[aac-write][tag-edit]") {
    const bool adif = GENERATE(false, true);
    const Bytes body = cat(song(adif), wc::id3v1_tag("Inside", "Inside"));
    const TagFile s(cat(body, wc::ape_tag("Title", "Old")), "song.aac");
    REQUIRE(tag_of(s.h, {AG4_TAG_ID3V1}) == 0);
    set_title(s.h, ape_of(s.h), "New");
    REQUIRE(save(s.h) == AG4_OK);
    const Bytes now = s.contents();
    CHECK(slice(now, 0, body.size()) == body);
    REQUIRE(ag4_remove_tag(s.h.file, ape_of(s.h), nullptr) == AG4_OK);
    CHECK(save(s.h) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(s.contents() == now);
}

TEST_CASE("aac: bytes that would be a tag from inside the first header are none for a save", "[aac-write][tag-edit]") {
    const bool adif = GENERATE(false, true);
    const Bytes before = tag_like_end(adif);
    const TagFile s(before, "song.aac");
    REQUIRE(tag_count(s.h) == 0);
    set_title(s.h, add(s.h, AG4_TAG_ID3V2_3), "two");
    REQUIRE(save(s.h) == AG4_OK);
    const Bytes now = s.contents();
    CHECK(slice(now, now.size() - before.size(), now.size()) == before);
    CHECK(tag_count(s.h) == 1);
}

TEST_CASE("aac: a general field goes into the tag that is there", "[aac-write][set-field]") {   // the rules: test_tag_rules_save.cpp
    const bool adif = GENERATE(false, true);
    const TagFile s(cat(song(adif), wc::ape_tag("Title", "Old")), "song.aac");
    CHECK(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    CHECK(tag_count(s.h) == 1);
    CHECK(save(s.h) == AG4_OK);
    CHECK(tag_field(s.h, ape_of(s.h), AG4_FIELD_TITLE) == "New");
}

TEST_CASE("aac: a stream under another name, or without an extension, is recognised after the save", "[aac-write][tag-edit]") {
    const std::string name = GENERATE("song.mp3", "song", "song.bin");
    const int32_t type = GENERATE(as<int32_t>{}, AG4_TAG_ID3V2_3, AG4_TAG_APE2, AG4_TAG_ID3V1);
    const TagFile s(song(false), name);
    set_title(s.h, add(s.h, type), "T");
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(tag_field(s.h, tag_of(s.h, {type}), AG4_FIELD_TITLE) == "T");
}

TEST_CASE("aac: a file of one frame gets each tag", "[aac-write][tag-edit]") {
    const int32_t type = GENERATE(as<int32_t>{}, AG4_TAG_ID3V2_4, AG4_TAG_APE2, AG4_TAG_ID3V1);
    const Bytes audio = song(false, [](aacb::Params& p) { p.streams[0].frames = 1; });
    const TagFile s(audio, "song.aac");
    set_title(s.h, add(s.h, type), "T");
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(tag_field(s.h, tag_of(s.h, {type}), AG4_FIELD_TITLE) == "T");
    REQUIRE(ag4_remove_tag(s.h.file, tag_of(s.h, {type}), nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(s.contents() == audio);
}

TEST_CASE("aac: junk between the tag and the first frame stays", "[aac-write][tag-edit]") {
    const bool adif = GENERATE(false, true);
    const auto junk = [](aacb::Params& p) {
        p.gap_zeros = 40;
        p.gap_junk = 60;
    };
    const Bytes rest = song(adif, junk);
    const TagFile s(rest, "song.aac");
    set_title(s.h, add(s.h, AG4_TAG_ID3V2_3), "T");
    REQUIRE(save(s.h) == AG4_OK);
    for (const std::string title : {"Title", "A title that is longer than the one before"}) {
        set_title(s.h, id3v2_of(s.h), title);
        REQUIRE(save(s.h) == AG4_OK);
        const Bytes now = s.contents();
        CHECK(slice(now, now.size() - rest.size(), now.size()) == rest);
        CHECK(tag_field(s.h, id3v2_of(s.h), AG4_FIELD_TITLE) == title);
    }
    REQUIRE(ag4_remove_tag(s.h.file, id3v2_of(s.h), nullptr) == AG4_OK);
    REQUIRE(save(s.h) == AG4_OK);
    CHECK(s.contents() == rest);
}

TEST_CASE("aac: an ID3v2 tag between two frames stays and is no target", "[aac-write][tag-edit]") {
    const Bytes audio = song(false, [](aacb::Params& p) { p.streams[0].inside = {{4, aacb::TagSpec::id3v2(3)}}; });
    const TagFile s(audio, "song.aac");
    REQUIRE(tag_count(s.h) == 0);
    set_title(s.h, add(s.h, AG4_TAG_ID3V2_3), "T");
    REQUIRE(save(s.h) == AG4_OK);
    const Bytes now = s.contents();
    CHECK(slice(now, now.size() - audio.size(), now.size()) == audio);
    CHECK(tag_count(s.h) == 1);
}

// An ID3v2 tag whose size field is too large holds the first bytes of the audio.  They go with the tag, and the save says so (owner, 2026-12-24).
namespace {

// The size field of the tag at the start raised by `more`.
Bytes with_larger_size(Bytes b, size_t more) {
    size_t size = 0;
    for (size_t i = 6; i < 10; ++i) size = size << 7 | static_cast<size_t>(b[i]);
    size += more;
    for (size_t i = 0; i < 4; ++i) b[9 - i] = static_cast<std::byte>(size >> (7 * i) & 0x7F);
    return b;
}

}  // namespace

TEST_CASE("id3v2: audio inside a tag with a size field too large: its removal and its change warn", "[aac-write][tag-edit]") {
    const bool mp3 = GENERATE(false, true);
    const size_t padding = GENERATE(size_t{0}, size_t{300});
    const int action = GENERATE(0, 1, 2);   // the tag removed, its title changed, its last frames removed
    CAPTURE(mp3, padding, action);
    const Bytes audio = mp3 ? wc::audio_10000() : song(false);
    const Bytes tag = wc::id3v2_tag(10 + 20 + 21 + padding, "Old title", "Old artist");   // the header, TIT2, TPE1
    const TagFile s(with_larger_size(cat(tag, audio), 107), mp3 ? "song.mp3" : "song.aac");
    const int64_t id = id3v2_of(s.h);
    REQUIRE(id != 0);
    if (action == 0) REQUIRE(ag4_remove_tag(s.h.file, id, nullptr) == AG4_OK);
    if (action == 1) set_title(s.h, id, "New title");
    if (action == 2) {
        REQUIRE(ag4_remove_tag_field(s.h.file, id, AG4_FIELD_TITLE, nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag_field(s.h.file, id, AG4_FIELD_ARTIST, nullptr) == AG4_OK);
    }
    CHECK(save(s.h) == AG4_OK_WITH_WARNINGS);
    CHECK(messages(s.h).find("107 bytes behind the last frame (from offset " + std::to_string(tag.size()) + ")") != std::string::npos);
}

TEST_CASE("id3v2: a tag with padding or a footer is removed and changed without a warning", "[aac-write][tag-edit]") {
    const bool footer = GENERATE(false, true);
    const bool remove = GENERATE(false, true);
    if (footer && !remove) return;   // the change drops the footer, with its own warning
    const TagFile s(song(false, [&](aacb::Params& p) { p.front = {aacb::TagSpec::id3v2(4, footer ? 0 : 300, footer)}; }), "song.aac");
    if (remove) REQUIRE(ag4_remove_tag(s.h.file, id3v2_of(s.h), nullptr) == AG4_OK);
    else set_title(s.h, id3v2_of(s.h), "New");
    CHECK(save(s.h) == AG4_OK);
    CHECK(messages(s.h).find("warning") == std::string::npos);
}

// The planner refuses such a plan (check B), so the executor gets the plan of the same file without the four bytes, as in test_ape_audio_save.cpp.
TEST_CASE("executor: raw AAC: a new tag that makes the reader take the end of the audio for a tag is refused", "[aac-write][executor]") {
    // a bit rate of 0: no duration, which the comparison of the models would find first
    const Bytes clean = song(true, [](aacb::Params& p) { p.adif->bit_rate = 0; });
    Bytes marked = clean;
    REQUIRE(marked.size() > 400);
    for (size_t i = 0; i < 4; ++i) marked[marked.size() - 227 + i] = static_cast<std::byte>("TAG+"[i]);
    ag4::ConfigValues config;
    config.assign_int(AG4_OPT_VERIFY, AG4_VERIFY_STRUCTURE);
    const auto model_of = [&](const Bytes& b) {
        const ag4::MemorySource src{std::span<const std::byte>(b)};
        return ag4::read_model(src, "aac", config, false);
    };
    ag4::TagEdits edits;
    edits.add_new(uint64_t{1} << 41, ag4::TagType::Id3v1);
    edits.append(uint64_t{1} << 41, ag4::FieldEdit{ag4::Field::Title, std::string("New")});
    const auto plan_of = [&](const Bytes& b) {
        const ag4::MemorySource src{std::span<const std::byte>(b)};
        return ag4::plan_aac_tags(model_of(b), src, edits, config);
    };
    CHECK(wc::status_of([&] { (void)plan_of(marked); }) == AG4_VALUE_NOT_REPRESENTABLE);

    const ag4::WritePlan plan = plan_of(clean);
    const ag4::FileModel model = model_of(marked);
    REQUIRE(model.tags.empty());
    execfix::Sim sim(marked);
    ag4::CallContext context(nullptr);
    ag4::FileModel written;
    ag4::Identity identity;
    std::string message;
    const ag4_status st = wc::status_of([&] {
        (void)ag4::execute_save(sim.fs, execfix::kFile, execfix::identity_in(sim.fs, execfix::kFile), model, model.audio_ranges, plan, config, context, written, identity, execfix::fixed());
    }, &message);
    CHECK(message.find("the reader takes the end of the audio for a tag") != std::string::npos);
    CHECK(st == AG4_VERIFICATION_FAILED);
    CHECK(sim.fs.contents(execfix::kFile) == marked);
}
