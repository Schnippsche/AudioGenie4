// SPDX-License-Identifier: LGPL-2.1-or-later
// New tags around a FLAC stream and behind a WAV or AIFF form through the C API (A2 of the audit "the caller decides", plan 2026-12-24-caller-decides-a2.md).
// The expected files are those of tools/check/around_audio_reference.py (tests/data/around_audio/vectors.txt) or are put together by bytes here.
#include "catch2/catch_amalgamated.hpp"

#include "support/flac_write_checks.hpp"
#include "support/id3v2_builder.hpp"
#include "support/picture_checks.hpp"
#include "support/riff_builder.hpp"
#include "support/tag_save.hpp"
#include "support/wav_write_checks.hpp"
#include "support/write_checks.hpp"
#include "write/flac_plan.hpp"

#include <ag4/ag4.h>

#include <map>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace fbl = testsupport::flacb;
namespace wc = writecheck;
using namespace tagsave;

const char* const kFlacInfo = "other programs may take a tag behind a FLAC stream for damaged audio (flac refuses to decode such a file)";
const char* const kAloneWarning = "the Lyrics3 tag stays without the ID3v1 tag";

int64_t add(const Handle& h, int32_t type) {
    int64_t id = 0;
    REQUIRE(ag4_add_tag(h.file, type, &id, nullptr) == AG4_OK);
    return id;
}

void set(const Handle& h, int64_t tag, int32_t field, const char* value) { REQUIRE(ag4_set_tag_field(h.file, tag, field, value, nullptr) == AG4_OK); }

bool good(ag4_status st) { return st == AG4_OK || st == AG4_OK_WITH_WARNINGS; }

Bytes slice(const Bytes& b, size_t from, size_t n) {
    REQUIRE(from + n <= b.size());
    return Bytes(b.begin() + static_cast<std::ptrdiff_t>(from), b.begin() + static_cast<std::ptrdiff_t>(from + n));
}

Bytes lyrics3() { return wc::mb::text("LYRICSBEGINLYR00005hello000024LYRICS200"); }

// The exact audio ranges of the file: the bytes, joined.
Bytes audio_bytes(const Handle& h, const Bytes& file) {
    int32_t n = 0;
    ag4_get_audio_ranges(h.file, nullptr, nullptr, 0, &n, nullptr);
    std::vector<int64_t> pairs(static_cast<size_t>(n) * 2);
    REQUIRE(ag4_get_audio_ranges(h.file, nullptr, pairs.data(), n, &n, nullptr) == AG4_OK);
    Bytes out;
    for (size_t i = 0; i + 1 < pairs.size(); i += 2) out = cat(out, slice(file, static_cast<size_t>(pairs[i]), static_cast<size_t>(pairs[i + 1])));
    return out;
}

std::string digest(const Handle& h) {
    std::array<uint8_t, 16> out{};
    REQUIRE(ag4_audio_digest(h.file, AG4_DIGEST_MD5, nullptr, out.data(), 16, nullptr, nullptr) == AG4_OK);
    return std::string(out.begin(), out.end());
}

fbl::Block comment(const std::vector<std::string>& fields) { return fbl::vorbis_comment("ref", fields); }
Bytes flac_song() { return flacwrite::flac_stream({comment({"TITLE=Stream"}), fbl::padding(300)}); }

}  // namespace

// ---- FLAC

TEST_CASE("flac: new tags around the stream: every saved file is the file of the reference", "[outer-tags][flac][tag-edit]") {
    check_vectors([](const Vector& v) { return v.kind == "flac"; }, 50);
}

TEST_CASE("flac: ID3v2, APE and ID3v1 can be created around the stream, once each, each at its place", "[outer-tags][flac][tag-edit]") {
    const int32_t v2_type = GENERATE(as<int32_t>{}, AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4);
    const int32_t ape_type = GENERATE(as<int32_t>{}, AG4_TAG_APE1, AG4_TAG_APE2);
    const Bytes stream = flac_song();
    const TagFile s(stream, "song.flac");
    const std::string before = digest(s.h);
    for (const int32_t type : {AG4_TAG_ID3V2_2, AG4_TAG_ID3V2_IN_CONTAINER, AG4_TAG_RIFF_INFO}) {   // Lyrics3: test_other_tags_stay.cpp
        INFO(type);
        int64_t id = 0;
        ag4_error* e = nullptr;
        CHECK(ag4_add_tag(s.h.file, type, &id, &e) == AG4_UNSUPPORTED);
        CHECK(message_of(e) == "a tag of this type cannot be created in a FLAC file");
    }
    for (const int32_t type : {int32_t{AG4_TAG_ID3V1}, ape_type, v2_type}) {
        INFO(type);
        set(s.h, add(s.h, type), AG4_FIELD_TITLE, "T");
        int64_t id = 0;
        CHECK(ag4_add_tag(s.h.file, type, &id, nullptr) == AG4_UNSUPPORTED);
    }
    int64_t id = 0;
    CHECK(ag4_add_tag(s.h.file, ape_type == AG4_TAG_APE1 ? AG4_TAG_APE2 : AG4_TAG_APE1, &id, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_add_tag(s.h.file, v2_type == AG4_TAG_ID3V2_3 ? AG4_TAG_ID3V2_4 : AG4_TAG_ID3V2_3, &id, nullptr) == AG4_UNSUPPORTED);
    REQUIRE(good(save(s.h)));
    const Bytes now = s.contents();
    ag4_tag_info info{};
    info.struct_size = sizeof info;
    REQUIRE(ag4_get_tag_info(s.h.file, id3v2_of(s.h), &info, nullptr) == AG4_OK);
    CHECK(info.offset == 0);
    CHECK(info.type == v2_type);
    const size_t front = static_cast<size_t>(info.length);
    CHECK(slice(now, front, stream.size()) == stream);
    REQUIRE(ag4_get_tag_info(s.h.file, tag_of(s.h, {ape_type}), &info, nullptr) == AG4_OK);
    CHECK(info.offset == static_cast<int64_t>(front + stream.size()));
    CHECK(info.offset + info.length + 128 == static_cast<int64_t>(now.size()));
    for (const int64_t tag : {id3v2_of(s.h), ape_of(s.h), tag_of(s.h, {AG4_TAG_ID3V1})}) CHECK(tag_field(s.h, tag, AG4_FIELD_TITLE) == "T");
    CHECK(tag_field(s.h, tag_of(s.h, {AG4_TAG_VORBIS_COMMENT}), AG4_FIELD_TITLE) == "Stream");
    CHECK(digest(s.h) == before);
    CHECK(ag4_add_tag(s.h.file, AG4_TAG_ID3V1, &id, nullptr) == AG4_UNSUPPORTED);   // now the file holds one
}

TEST_CASE("flac: a new tag behind the stream says what other programs do with it, one in front does not", "[outer-tags][flac][tag-edit]") {
    const auto [type, told] = GENERATE(table<int32_t, bool>({{AG4_TAG_APE2, true}, {AG4_TAG_APE1, true}, {AG4_TAG_ID3V1, true}, {AG4_TAG_ID3V2_3, false}, {AG4_TAG_ID3V2_4, false}}));
    CAPTURE(type);
    const TagFile s(flac_song(), "song.flac");
    const int64_t tag = add(s.h, type);
    SECTION("with a title") {
        set(s.h, tag, AG4_FIELD_TITLE, "T");
        CHECK(save(s.h) == AG4_OK);
        CHECK((messages(s.h).find(std::string("info\t") + kFlacInfo) != std::string::npos) == told);
        // a change of the tag that stands there is no new one
        set(s.h, tag_of(s.h, {type}), AG4_FIELD_TITLE, "U");
        CHECK(save(s.h) == AG4_OK);
        CHECK(messages(s.h).find(kFlacInfo) == std::string::npos);
    }
    SECTION("empty: only a new ID3v1 tag is written") {
        const Bytes before = s.contents();
        CHECK(save(s.h) == AG4_OK);
        const bool v1 = type == AG4_TAG_ID3V1;
        CHECK((messages(s.h).find(kFlacInfo) != std::string::npos) == v1);
        CHECK(s.contents().size() == before.size() + (v1 ? 128 : 0));
        if (!v1) CHECK(messages(s.h).find("it was not written") != std::string::npos);
    }
}

TEST_CASE("flac: a stream whose last frame is cut off, or with foreign bytes behind it, keeps its audio beside a new tag", "[outer-tags][flac][tag-edit]") {
    const bool cut = GENERATE(true, false);
    const int32_t type = GENERATE(as<int32_t>{}, AG4_TAG_APE2, AG4_TAG_APE1, AG4_TAG_ID3V1);
    CAPTURE(cut, type);
    Bytes song = flac_song();
    if (cut) song.resize(song.size() - 11);
    else song = cat(song, Bytes(50, std::byte{0x37}));
    const TagFile s(song, "song.flac");
    const std::string before = digest(s.h);
    const Bytes audio = audio_bytes(s.h, song);
    REQUIRE_FALSE(audio.empty());
    set(s.h, add(s.h, type), AG4_FIELD_TITLE, "T");
    REQUIRE(good(save(s.h)));
    const Bytes now = s.contents();
    CHECK(slice(now, 0, song.size()) == song);
    const TagFile back(now, "song.flac");
    CHECK(tag_field(back.h, tag_of(back.h, {type}), AG4_FIELD_TITLE) == "T");
    CHECK(audio_bytes(back.h, now) == audio);
    CHECK(digest(back.h) == before);
}

TEST_CASE("flac: one set changes the comment, adds a picture block and makes the tags around the stream", "[outer-tags][flac][tag-edit][picture]") {
    const Bytes stream = flac_song();
    const TagFile s(stream, "song.flac");
    const std::string before = digest(s.h);
    set(s.h, tag_of(s.h, {AG4_TAG_VORBIS_COMMENT}), AG4_FIELD_TITLE, "A title that is longer than the one the stream had");
    const Bytes image = pictest::image(pictest::kImages[0].name);
    const auto* data = reinterpret_cast<const uint8_t*>(image.data());
    REQUIRE(ag4_add_picture(s.h.file, add(s.h, AG4_TAG_FLAC_PICTURES), 3, "", data, static_cast<int32_t>(image.size()), nullptr, nullptr) == AG4_OK);
    set(s.h, add(s.h, AG4_TAG_ID3V2_4), AG4_FIELD_TITLE, "Front");
    set(s.h, add(s.h, AG4_TAG_APE2), AG4_FIELD_TITLE, "Behind");
    set(s.h, add(s.h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "Last");
    REQUIRE(good(save(s.h)));
    const Bytes now = s.contents();
    const TagFile back(now, "song.flac");
    ag4_tag_info info{};
    info.struct_size = sizeof info;
    REQUIRE(ag4_get_tag_info(back.h.file, id3v2_of(back.h), &info, nullptr) == AG4_OK);
    const flacwrite::Chain chain = flacwrite::parse_chain(now, static_cast<uint64_t>(info.length));
    CHECK(flacwrite::chain_is_valid(chain));
    const flacwrite::Chain old = flacwrite::parse_chain(stream);
    const size_t frames = stream.size() - static_cast<size_t>(old.audio_start);
    CHECK(slice(now, static_cast<size_t>(chain.audio_start), frames) == slice(stream, static_cast<size_t>(old.audio_start), frames));
    CHECK(tag_field(back.h, tag_of(back.h, {AG4_TAG_VORBIS_COMMENT}), AG4_FIELD_TITLE) == "A title that is longer than the one the stream had");
    CHECK(tag_field(back.h, id3v2_of(back.h), AG4_FIELD_TITLE) == "Front");
    CHECK(tag_field(back.h, ape_of(back.h), AG4_FIELD_TITLE) == "Behind");
    CHECK(tag_field(back.h, tag_of(back.h, {AG4_TAG_ID3V1}), AG4_FIELD_TITLE) == "Last");
    CHECK(pictest::read_pictures(back.h.file).size() == 1);
    CHECK(digest(back.h) == before);
}

TEST_CASE("flac: a tag removed and made anew in one set: no warning of a Lyrics3 tag left alone", "[outer-tags][flac][tag-edit]") {
    const Bytes stream = flac_song();
    const TagFile s(cat(cat(stream, lyrics3()), wc::id3v1_tag("Old", "Old")), "song.flac");
    REQUIRE(ag4_remove_tag(s.h.file, tag_of(s.h, {AG4_TAG_ID3V1}), nullptr) == AG4_OK);
    SECTION("made anew") {
        set(s.h, add(s.h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "New");
        CHECK(save(s.h) == AG4_OK);
        CHECK(messages(s.h).find(kAloneWarning) == std::string::npos);
        const Bytes now = s.contents();
        REQUIRE(now.size() == stream.size() + lyrics3().size() + 128);
        CHECK(slice(now, 0, stream.size() + lyrics3().size()) == cat(stream, lyrics3()));
        CHECK(tag_field(s.h, tag_of(s.h, {AG4_TAG_ID3V1}), AG4_FIELD_TITLE) == "New");
        CHECK(tag_field(s.h, tag_of(s.h, {AG4_TAG_ID3V1}), AG4_FIELD_ARTIST) != "Old");
    }
    SECTION("only removed") {
        CHECK(save(s.h) == AG4_OK_WITH_WARNINGS);
        CHECK(messages(s.h).find(kAloneWarning) != std::string::npos);
    }
}

TEST_CASE("flac: a picture goes into a new ID3v2 tag and a new APE v2 tag, not into a new APE v1 tag", "[outer-tags][flac][tag-edit][picture]") {
    const Bytes image = pictest::image(pictest::kImages[0].name);
    const auto* data = reinterpret_cast<const uint8_t*>(image.data());
    const int32_t size = static_cast<int32_t>(image.size());
    const Bytes stream = flac_song();
    const TagFile s(stream, "song.flac");
    SECTION("ID3v2 and APE v2") {
        REQUIRE(ag4_add_picture(s.h.file, add(s.h, AG4_TAG_ID3V2_3), 3, "front", data, size, nullptr, nullptr) == AG4_OK);
        REQUIRE(ag4_add_picture(s.h.file, add(s.h, AG4_TAG_APE2), 4, "back", data, size, nullptr, nullptr) == AG4_OK);
        REQUIRE(good(save(s.h)));
        const std::vector<pictest::Pic> pictures = pictest::read_pictures(s.h.file);
        REQUIRE(pictures.size() == 2);
        const auto in = [&](int64_t tag) { return pictures[0].tag == tag ? pictures[0] : pictures[1]; };
        CHECK(in(id3v2_of(s.h)).data == image);
        CHECK(in(id3v2_of(s.h)).type == 3);
        CHECK(in(ape_of(s.h)).data == image);
        CHECK(in(ape_of(s.h)).type == 4);
    }
    SECTION("APE v1") {
        CHECK(ag4_add_picture(s.h.file, add(s.h, AG4_TAG_APE1), 3, "", data, size, nullptr, nullptr) == AG4_UNSUPPORTED);
        CHECK(s.contents() == stream);
    }
}

TEST_CASE("flac: a new tag around the stream cannot be written in place", "[outer-tags][flac][tag-edit]") {
    const int32_t type = GENERATE(as<int32_t>{}, AG4_TAG_ID3V2_3, AG4_TAG_APE2, AG4_TAG_APE1, AG4_TAG_ID3V1);
    CAPTURE(type);
    const Bytes stream = flac_song();
    const TagFile s(stream, "song.flac");
    set(s.h, add(s.h, type), AG4_FIELD_TITLE, "T");
    CHECK(save(s.h, AG4_WRITE_IN_PLACE_ONLY) == AG4_UNSUPPORTED);
    CHECK(s.contents() == stream);
    CHECK(good(save(s.h)));   // the changes are still there
    CHECK(tag_field(s.h, tag_of(s.h, {type}), AG4_FIELD_TITLE) == "T");
}

TEST_CASE("flac: the general fields go into the Vorbis comment alone, also beside new tags around the stream", "[outer-tags][flac][set-field]") {
    const TagFile s(flac_song(), "song.flac");
    const int64_t v1 = add(s.h, AG4_TAG_ID3V1);
    set(s.h, v1, AG4_FIELD_ARTIST, "Mine");
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "General", nullptr) == AG4_OK);
    REQUIRE(good(save(s.h)));
    CHECK(tag_field(s.h, tag_of(s.h, {AG4_TAG_VORBIS_COMMENT}), AG4_FIELD_TITLE) == "General");
    CHECK(tag_field(s.h, tag_of(s.h, {AG4_TAG_ID3V1}), AG4_FIELD_ARTIST) == "Mine");
    CHECK(tag_field(s.h, tag_of(s.h, {AG4_TAG_ID3V1}), AG4_FIELD_TITLE) != "General");
}

// ---- WAV and AIFF

namespace {

namespace rb = testsupport::riffb;

enum class Shape { Riff, Rifx, Rf64, Bw64, Aiff, Aifc };

bool is_aiff(Shape s) { return s == Shape::Aiff || s == Shape::Aifc; }
const char* name_of(Shape s) { return is_aiff(s) ? "song.aiff" : "song.wav"; }

// A form with the title "In the form".  `odd`: the last chunk has an odd size and no pad byte, and the size of the form agrees with the bytes.
Bytes form_of(Shape s, bool odd = false) {
    const bool big = s == Shape::Rifx, sixty_four = s == Shape::Rf64 || s == Shape::Bw64;
    const rb::Form form = s == Shape::Riff ? rb::Form::Riff : s == Shape::Rifx ? rb::Form::Rifx : s == Shape::Rf64 ? rb::Form::Rf64
                        : s == Shape::Bw64 ? rb::Form::Bw64 : s == Shape::Aiff ? rb::Form::Aiff : rb::Form::Aifc;
    const auto build = [&](uint64_t size64, std::optional<uint32_t> size32) {
        std::vector<rb::Chunk> cs;
        if (sixty_four) cs.push_back(rb::ds64(size64, 400, s == Shape::Bw64 ? 0 : 100));
        if (s == Shape::Aifc) {
            cs.push_back(rb::fver());
            cs.push_back(rb::comm_c(2, 100, 16, 44100, "sowt", ""));
        } else if (s == Shape::Aiff) {
            cs.push_back(rb::comm(2, 100, 16, 44100));
        } else {
            cs.push_back(rb::fmt_pcm(2, 44100, 16, 1, big));
        }
        cs.push_back(is_aiff(s) ? rb::text("NAME", "In the form") : rb::list("INFO", {rb::zstr("INAM", "In the form")}, big));
        cs.push_back(is_aiff(s) ? rb::ssnd(rb::pcm_payload(100, 2, 16, true, true)) : rb::data(rb::pcm_payload(100, 2, 16, big)));
        if (odd) cs.push_back(rb::Chunk{"XTRA", Bytes(7, std::byte{0x55}), {}});
        return rb::file(form, cs, size32);
    };
    Bytes f = build(0, {});
    const size_t size = f.size() - (odd ? 1 : 0);
    f = sixty_four ? build(size - 8, {}) : build(0, static_cast<uint32_t>(size - 8));
    f.resize(size);
    return f;
}

int64_t title_tag(const Handle& h) { return tag_of(h, {AG4_TAG_RIFF_INFO, AG4_TAG_AIFF_TEXT}); }

ag4_status save_with(const Handle& h, int32_t option, int64_t value) {
    ag4_config* config = nullptr;
    REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(config, option, value, nullptr) == AG4_OK);
    ag4_call_options options{};
    options.struct_size = sizeof options;
    options.config = config;
    const ag4_status st = ag4_save_changes(h.file, &options, nullptr, nullptr);
    ag4_config_free(config);
    return st;
}

size_t count_of(const std::string& all, const std::string& part) {
    size_t n = 0;
    for (size_t at = all.find(part); at != std::string::npos; at = all.find(part, at + 1)) ++n;
    return n;
}

}  // namespace

TEST_CASE("wav, aiff: new tags behind the form: every saved file is the file of the reference", "[outer-tags][wav][aiff][tag-edit]") {
    const std::string kind = GENERATE("wav", "aiff");
    check_vectors([&](const Vector& v) { return v.kind == kind; }, 60);
}

TEST_CASE("wav, aiff: which tags can be created", "[outer-tags][wav][aiff][tag-edit]") {
    const Shape shape = GENERATE(Shape::Riff, Shape::Aiff);
    const Bytes form = form_of(shape);
    for (int32_t type = AG4_TAG_NONE + 1; type <= AG4_TAG_ASF_METADATA; ++type) {
        CAPTURE(type);
        const TagFile s(form, name_of(shape));
        REQUIRE(ag4_remove_tag(s.h.file, title_tag(s.h), nullptr) == AG4_OK);   // so that only the type decides
        const bool allowed = type == AG4_TAG_ID3V1 || type == AG4_TAG_APE1 || type == AG4_TAG_APE2 || type == AG4_TAG_ID3V2_3 || type == AG4_TAG_ID3V2_4 || type == AG4_TAG_ID3V2_IN_CONTAINER ||
                             type == (is_aiff(shape) ? AG4_TAG_AIFF_TEXT : AG4_TAG_RIFF_INFO);
        int64_t id = 0;
        ag4_error* e = nullptr;
        CHECK(ag4_add_tag(s.h.file, type, &id, &e) == (allowed ? AG4_OK : AG4_UNSUPPORTED));
        const bool lyrics3 = type == AG4_TAG_LYRICS3V1 || type == AG4_TAG_LYRICS3V2;   // with a message of its own (test_other_tags_stay.cpp)
        if (!allowed) CHECK(message_of(e) == (lyrics3 ? "Lyrics3 tags are read and can be removed, not written: use the field Lyrics of an ID3v2 or APE tag"
                                                      : std::string("a tag of this type cannot be created in ") + (is_aiff(shape) ? "an AIFF file" : "a WAV file")));
    }
}

TEST_CASE("wav, aiff: APE and ID3v1 are made behind every form, which stays as it is, also with an odd end and with foreign bytes behind it", "[outer-tags][wav][aiff][tag-edit]") {
    const Shape shape = GENERATE(Shape::Riff, Shape::Rifx, Shape::Rf64, Shape::Bw64, Shape::Aiff, Shape::Aifc);
    const auto [odd, foreign] = GENERATE(table<bool, bool>({{false, false}, {true, false}, {false, true}}));
    const int32_t ape_type = GENERATE(as<int32_t>{}, AG4_TAG_APE1, AG4_TAG_APE2);
    CAPTURE(static_cast<int>(shape), odd, foreign, ape_type);
    Bytes form = form_of(shape, odd);
    REQUIRE((form.size() % 2 == 1) == odd);
    if (foreign) form = cat(form, Bytes(40, std::byte{0x37}));
    const TagFile s(form, name_of(shape));
    const std::string before = digest(s.h);
    const Bytes audio = audio_bytes(s.h, form);
    set(s.h, add(s.h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "Last");
    set(s.h, add(s.h, ape_type), AG4_FIELD_TITLE, "Behind");
    for (const int32_t type : {AG4_TAG_ID3V1, AG4_TAG_APE1, AG4_TAG_APE2}) {
        int64_t id = 0;
        ag4_error* e = nullptr;
        CHECK(ag4_add_tag(s.h.file, type, &id, &e) == AG4_UNSUPPORTED);
        CHECK(message_of(e) == "the file holds a tag of this type: change that one, or remove it first");
    }
    CHECK(save(s.h) == AG4_OK);
    CHECK(messages(s.h).find("info\t") == std::string::npos);
    const Bytes now = s.contents();
    CHECK(slice(now, 0, form.size()) == form);
    const TagFile back(now, name_of(shape));
    CHECK(tag_field(back.h, title_tag(back.h), AG4_FIELD_TITLE) == "In the form");
    CHECK(tag_field(back.h, tag_of(back.h, {ape_type}), AG4_FIELD_TITLE) == "Behind");
    CHECK(tag_field(back.h, tag_of(back.h, {AG4_TAG_ID3V1}), AG4_FIELD_TITLE) == "Last");
    CHECK(audio_bytes(back.h, now) == audio);
    CHECK(digest(back.h) == before);
}

TEST_CASE("wav, aiff: a form that runs past the end of the file takes no tag behind it", "[outer-tags][wav][aiff][tag-edit]") {
    const Shape shape = GENERATE(Shape::Riff, Shape::Rf64, Shape::Aiff);
    const int32_t type = GENERATE(as<int32_t>{}, AG4_TAG_APE2, AG4_TAG_ID3V1);
    CAPTURE(static_cast<int>(shape), type);
    Bytes form = form_of(shape);
    form.resize(form.size() - 40);
    const TagFile s(form, name_of(shape));
    int64_t id = 0;
    ag4_status st = ag4_add_tag(s.h.file, type, &id, nullptr);
    if (st == AG4_OK) st = save(s.h);
    CHECK(st == AG4_UNSUPPORTED);
    CHECK(s.contents() == form);
}

TEST_CASE("wav, aiff: one set changes the text of the form, makes a chunk in it and the tags behind it", "[outer-tags][wav][aiff][tag-edit]") {
    const Shape shape = GENERATE(Shape::Riff, Shape::Rifx, Shape::Rf64, Shape::Bw64, Shape::Aiff, Shape::Aifc);
    CAPTURE(static_cast<int>(shape));
    const Bytes form = form_of(shape);
    const TagFile s(form, name_of(shape));
    const std::string before = digest(s.h);
    set(s.h, title_tag(s.h), AG4_FIELD_TITLE, "A title in the form that is longer than the old one");
    set(s.h, add(s.h, AG4_TAG_APE2), AG4_FIELD_TITLE, "Behind");
    set(s.h, add(s.h, AG4_TAG_ID3V2_4), AG4_FIELD_TITLE, "Chunk");
    set(s.h, add(s.h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "Last");
    REQUIRE(good(save(s.h)));
    const Bytes now = s.contents();
    const TagFile back(now, name_of(shape));
    ag4_tag_info info{};
    info.struct_size = sizeof info;
    REQUIRE(ag4_get_tag_info(back.h.file, ape_of(back.h), &info, nullptr) == AG4_OK);
    CHECK(info.offset + info.length + 128 == static_cast<int64_t>(now.size()));
    // the size of the form ends where the APE tag begins
    const uint64_t form_end = is_aiff(shape) ? 8 + wavwrite::rd(now, 4, 4, true) : 8 + wavwrite::parse_form(now).size;
    CHECK(static_cast<int64_t>(form_end) == info.offset);
    CHECK(tag_field(back.h, title_tag(back.h), AG4_FIELD_TITLE) == "A title in the form that is longer than the old one");
    CHECK(tag_field(back.h, tag_of(back.h, {AG4_TAG_ID3V2_IN_CONTAINER}), AG4_FIELD_TITLE) == "Chunk");
    CHECK(id3v2_of(back.h) == 0);   // the ID3v2 types mean the chunk
    CHECK(tag_field(back.h, ape_of(back.h), AG4_FIELD_TITLE) == "Behind");
    CHECK(tag_field(back.h, tag_of(back.h, {AG4_TAG_ID3V1}), AG4_FIELD_TITLE) == "Last");
    CHECK(digest(back.h) == before);
}

TEST_CASE("wav, aiff: a tag removed and made anew in one set: no warning of a Lyrics3 tag left alone", "[outer-tags][wav][aiff][tag-edit]") {
    const Shape shape = GENERATE(Shape::Riff, Shape::Aiff);
    const Bytes form = form_of(shape);
    const TagFile s(cat(cat(form, lyrics3()), wc::id3v1_tag("Old", "Old")), name_of(shape));
    REQUIRE(ag4_remove_tag(s.h.file, tag_of(s.h, {AG4_TAG_ID3V1}), nullptr) == AG4_OK);
    set(s.h, add(s.h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "New");
    CHECK(save(s.h) == AG4_OK);
    CHECK(messages(s.h).find(kAloneWarning) == std::string::npos);
    const Bytes now = s.contents();
    REQUIRE(now.size() == form.size() + lyrics3().size() + 128);
    CHECK(slice(now, 0, form.size() + lyrics3().size()) == cat(form, lyrics3()));
    CHECK(tag_field(s.h, tag_of(s.h, {AG4_TAG_ID3V1}), AG4_FIELD_TITLE) == "New");
}

TEST_CASE("wav, aiff: a picture goes into a new APE v2 tag behind the form", "[outer-tags][wav][aiff][tag-edit][picture]") {
    const Shape shape = GENERATE(Shape::Riff, Shape::Aiff);
    const Bytes image = pictest::image(pictest::kImages[0].name);
    const Bytes form = form_of(shape);
    const TagFile s(form, name_of(shape));
    REQUIRE(ag4_add_picture(s.h.file, add(s.h, AG4_TAG_APE2), 3, "front", reinterpret_cast<const uint8_t*>(image.data()), static_cast<int32_t>(image.size()), nullptr, nullptr) == AG4_OK);
    REQUIRE(good(save(s.h)));
    CHECK(slice(s.contents(), 0, form.size()) == form);
    const std::vector<pictest::Pic> pictures = pictest::read_pictures(s.h.file);
    REQUIRE(pictures.size() == 1);
    CHECK(pictures[0].tag == ape_of(s.h));
    CHECK(pictures[0].data == image);
}

TEST_CASE("wav, aiff: a new tag behind the form cannot be written in place", "[outer-tags][wav][aiff][tag-edit]") {
    const Shape shape = GENERATE(Shape::Riff, Shape::Aiff);
    const int32_t type = GENERATE(as<int32_t>{}, AG4_TAG_APE2, AG4_TAG_APE1, AG4_TAG_ID3V1);
    CAPTURE(type);
    const Bytes form = form_of(shape);
    const TagFile s(form, name_of(shape));
    set(s.h, add(s.h, type), AG4_FIELD_TITLE, "T");
    CHECK(save(s.h, AG4_WRITE_IN_PLACE_ONLY) == AG4_UNSUPPORTED);
    CHECK(s.contents() == form);
    CHECK(good(save(s.h)));   // the changes are still there
    CHECK(tag_field(s.h, tag_of(s.h, {type}), AG4_FIELD_TITLE) == "T");
}

TEST_CASE("wav, aiff: a new ID3v1 tag follows SecondaryTags for the general fields, a new APE tag gets none", "[outer-tags][wav][aiff][set-field]") {
    const Shape shape = GENERATE(Shape::Riff, Shape::Aiff);
    const int64_t policy = GENERATE(as<int64_t>{}, AG4_SECONDARY_SYNC_EXISTING, AG4_SECONDARY_LEAVE, AG4_SECONDARY_REMOVE);
    CAPTURE(static_cast<int>(shape), policy);
    const TagFile s(form_of(shape), name_of(shape));
    set(s.h, add(s.h, AG4_TAG_ID3V1), AG4_FIELD_ARTIST, "Mine");
    set(s.h, add(s.h, AG4_TAG_APE2), AG4_FIELD_ARTIST, "Mine too");
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "General", nullptr) == AG4_OK);
    REQUIRE(good(save_with(s.h, AG4_OPT_SECONDARY_TAGS, policy)));
    CHECK(tag_field(s.h, title_tag(s.h), AG4_FIELD_TITLE) == "General");
    const int64_t v1 = tag_of(s.h, {AG4_TAG_ID3V1});
    REQUIRE(v1 != 0);
    CHECK(tag_field(s.h, v1, AG4_FIELD_ARTIST) == "Mine");
    CHECK((tag_field(s.h, v1, AG4_FIELD_TITLE) == "General") == (policy == AG4_SECONDARY_SYNC_EXISTING));
    CHECK(tag_field(s.h, ape_of(s.h), AG4_FIELD_ARTIST) == "Mine too");
    CHECK(tag_field(s.h, ape_of(s.h), AG4_FIELD_TITLE) == "<NotFound>");
}

TEST_CASE("wav, aiff: a removed general field beside a new APE tag: the warning goes by the file the set writes (R8)", "[outer-tags][wav][aiff][set-field]") {
    const Shape shape = GENERATE(Shape::Riff, Shape::Aiff);
    const TagFile s(cat(form_of(shape), pictest::ape_tag_of({pictest::ape_item("Title", pictest::text_bytes("Old"))})), name_of(shape));
    REQUIRE(ape_of(s.h) != 0);
    REQUIRE(ag4_remove_tag(s.h.file, ape_of(s.h), nullptr) == AG4_OK);
    const int64_t ape = add(s.h, AG4_TAG_APE2);
    set(s.h, ape, AG4_FIELD_ARTIST, "New");
    REQUIRE(ag4_remove_field(s.h.file, AG4_FIELD_TITLE, nullptr) == AG4_OK);
    SECTION("the new tag has no title") {
        REQUIRE(good(save(s.h)));
        CHECK(messages(s.h).find("still holds") == std::string::npos);
    }
    SECTION("the new tag has a title") {
        set(s.h, ape, AG4_FIELD_TITLE, "Mine");
        REQUIRE(good(save(s.h)));
        CHECK(count_of(messages(s.h), "the APE tag still holds Title, so the field still reads its value") == 1);
        CHECK(count_of(messages(s.h), "still holds") == 1);
    }
}

TEST_CASE("wav, aiff: a removed general field beside an ID3v1 tag the set writes: the warning goes by the file the set writes (E3)", "[outer-tags][wav][aiff][set-field]") {
    const Shape shape = GENERATE(Shape::Riff, Shape::Aiff);
    const int64_t policy = GENERATE(as<int64_t>{}, AG4_SECONDARY_SYNC_EXISTING, AG4_SECONDARY_LEAVE, AG4_SECONDARY_REMOVE);
    CAPTURE(static_cast<int>(shape), policy);
    const char* const kStill = "the ID3v1 tag still holds Title, so the field still reads its value";
    const TagFile s(form_of(shape), name_of(shape));
    const int64_t made = add(s.h, AG4_TAG_ID3V1);
    set(s.h, made, AG4_FIELD_TITLE, "Mine");
    set(s.h, made, AG4_FIELD_ARTIST, "Mine too");
    SECTION("a new tag with the title") {
        REQUIRE(ag4_remove_field(s.h.file, AG4_FIELD_TITLE, nullptr) == AG4_OK);
        REQUIRE(good(save_with(s.h, AG4_OPT_SECONDARY_TAGS, policy)));
        const bool holds = policy != AG4_SECONDARY_SYNC_EXISTING;
        CHECK((tag_field(s.h, tag_of(s.h, {AG4_TAG_ID3V1}), AG4_FIELD_TITLE) == "Mine") == holds);
        CHECK(count_of(messages(s.h), kStill) == (holds ? 1u : 0u));
        CHECK(count_of(messages(s.h), "still holds") == (holds ? 1u : 0u));
    }
    SECTION("a tag of the file whose title the set takes out") {
        REQUIRE(good(save(s.h)));
        REQUIRE(ag4_remove_tag_field(s.h.file, tag_of(s.h, {AG4_TAG_ID3V1}), AG4_FIELD_TITLE, nullptr) == AG4_OK);
        REQUIRE(ag4_remove_field(s.h.file, AG4_FIELD_TITLE, nullptr) == AG4_OK);
        REQUIRE(good(save_with(s.h, AG4_OPT_SECONDARY_TAGS, policy)));
        CHECK(messages(s.h).find("still holds") == std::string::npos);
    }
}

TEST_CASE("wav, aiff: the warning of a removed field names the second chunk when that one holds it", "[outer-tags][wav][aiff][set-field]") {
    const auto warning_of = [](const Bytes& file, const char* name) {
        const TagFile s(file, name);
        set(s.h, add(s.h, AG4_TAG_APE2), AG4_FIELD_ARTIST, "Mine");   // a tag changed per tag: the planned file is asked
        REQUIRE(ag4_remove_field(s.h.file, AG4_FIELD_TITLE, nullptr) == AG4_OK);
        REQUIRE(good(save(s.h)));
        CHECK(count_of(messages(s.h), "still holds") == 1);
        return messages(s.h);
    };
    const Bytes first = wc::id3v2_tag(100, "First", "First artist"), second = wc::id3v2_tag(100, "Second", "Second artist");
    SECTION("AIFF: ID3 chunks") {
        const Bytes f = rb::file(rb::Form::Aiff, {rb::comm(2, 100, 16, 44100), rb::id3(first, true), rb::ssnd(rb::pcm_payload(100, 2, 16, true, true)), rb::id3(second, true)}, {});
        CHECK(count_of(warning_of(f, "song.aiff"), "a second ID3 chunk still holds Title, so the field still reads its value") == 1);
    }
    SECTION("WAV: id3 chunks") {
        const Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16, 1, false), rb::id3(first, false), rb::data(rb::pcm_payload(100, 2, 16, false)), rb::id3(second, false)}, {});
        CHECK(count_of(warning_of(f, "song.wav"), "a second ID3 chunk still holds Title, so the field still reads its value") == 1);
    }
    SECTION("WAV: INFO lists") {
        const Bytes f = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16, 1, false), rb::list("INFO", {rb::zstr("INAM", "First"), rb::zstr("IART", "First artist")}, false), rb::data(rb::pcm_payload(100, 2, 16, false)),
                                                  rb::list("INFO", {rb::zstr("INAM", "Second")}, false)}, {});
        CHECK(count_of(warning_of(f, "song.wav"), "a second INFO list still holds Title, so the field still reads its value") == 1);
    }
}

TEST_CASE("flac: a removed general field that a tag around the stream still holds gives a warning naming the tag", "[outer-tags][flac][set-field]") {
    const Bytes front = wc::id3v2_tag(100, "Front", "Front artist"), ape = wc::ape_tag("Title", "Behind"), v1 = wc::id3v1_tag("Last", "Last artist");
    const auto saved = [](const Bytes& file, const auto& changes) {
        const TagFile s(file, "song.flac");
        changes(s.h);
        REQUIRE(good(save(s.h)));
        return messages(s.h);
    };
    const auto remove_title = [](const Handle& h) { REQUIRE(ag4_remove_field(h.file, AG4_FIELD_TITLE, nullptr) == AG4_OK); };
    const auto names = [](const std::string& all, const std::string& tag) {
        return count_of(all, "still holds") == 1 && count_of(all, "the " + tag + " tag still holds Title, so the field still reads its value") == 1;
    };
    SECTION("each tag, the first one the reader asks") {
        CHECK(names(saved(cat(front, flac_song()), remove_title), "ID3v2"));
        CHECK(names(saved(cat(flac_song(), ape), remove_title), "APE"));
        CHECK(names(saved(cat(flac_song(), v1), remove_title), "ID3v1"));
        CHECK(names(saved(cat(cat(front, flac_song()), v1), remove_title), "ID3v2"));
    }
    SECTION("a value emptied is a removal, a value set is none") {
        CHECK(names(saved(cat(front, flac_song()), [](const Handle& h) { REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "", nullptr) == AG4_OK); }), "ID3v2"));
        CHECK(count_of(saved(cat(front, flac_song()), [](const Handle& h) { REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK); }), "still holds") == 0);
    }
    SECTION("a stream without a comment") {
        const std::string all = saved(cat(front, flacwrite::flac_stream({fbl::padding(300)})), remove_title);
        CHECK(names(all, "ID3v2"));
        CHECK(count_of(all, "there is nothing to remove") == 1);
    }
    SECTION("no other tag holds the field") {
        CHECK(count_of(saved(flac_song(), remove_title), "still holds") == 0);
        CHECK(count_of(saved(cat(front, flac_song()), [](const Handle& h) { REQUIRE(ag4_remove_field(h.file, AG4_FIELD_ALBUM, nullptr) == AG4_OK); }), "still holds") == 0);
    }
    SECTION("the tags as the set leaves them") {
        CHECK(count_of(saved(cat(front, flac_song()), [&](const Handle& h) {
                           remove_title(h);
                           REQUIRE(ag4_remove_tag(h.file, tag_of(h, {AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4}), nullptr) == AG4_OK);
                       }), "still holds") == 0);
        CHECK(names(saved(flac_song(), [&](const Handle& h) {
                        remove_title(h);
                        set(h, add(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "Mine");
                    }), "ID3v1"));
        // the comment itself: the caller wrote the value there after the removal
        CHECK(count_of(saved(cat(front, flac_song()), [&](const Handle& h) {
                           remove_title(h);
                           set(h, tag_of(h, {AG4_TAG_VORBIS_COMMENT}), AG4_FIELD_TITLE, "Mine");
                       }), "still holds") == 0);
    }
}

TEST_CASE("flac: a limit of the save below the tags of the file takes the warning of a removed field away, not the plan", "[outer-tags][flac][set-field]") {
    const flacwrite::Flac f(cat(wc::id3v2_tag(100, "Front", "Front artist"), flac_song()));
    const ag4::MemorySource src = f.source();
    ag4::EditSet edits;
    edits.remove(ag4::Field::Title);
    ag4::ConfigValues config;
    CHECK(ag4::plan_flac_save(f.model(), src, edits, config).warnings.size() == 1);
    config.assign_int(AG4_OPT_MAX_TAGS_PER_FILE, 1);
    CHECK(ag4::plan_flac_save(f.model(), src, edits, config).warnings.empty());   // the field path holds the set to no limit of the save
}

TEST_CASE("wav, aiff: a value the set writes into an ID3v2 chunk itself is not replaced by the one of the form, whatever the order of the calls", "[outer-tags][wav][aiff][set-field]") {
    const Shape shape = GENERATE(Shape::Riff, Shape::Aiff);
    const int64_t policy = GENERATE(as<int64_t>{}, AG4_SECONDARY_SYNC_EXISTING, AG4_SECONDARY_LEAVE, AG4_SECONDARY_REMOVE);
    const bool chunk_there = GENERATE(false, true);   // under Remove the chunk of the file takes the values of the form too (E1)
    const bool by_key = GENERATE(false, true);
    const bool field_first = GENERATE(false, true);
    CAPTURE(static_cast<int>(shape), policy, chunk_there, by_key, field_first);
    const TagFile s(form_of(shape), name_of(shape));
    set(s.h, title_tag(s.h), AG4_FIELD_COPYRIGHT, "Of the form");
    if (chunk_there) set(s.h, add(s.h, AG4_TAG_ID3V2_3), AG4_FIELD_ALBUM, "Old album");
    REQUIRE(good(save(s.h)));
    const int64_t chunk = chunk_there ? tag_of(s.h, {AG4_TAG_ID3V2_IN_CONTAINER}) : add(s.h, AG4_TAG_ID3V2_3);
    REQUIRE(chunk != 0);
    if (field_first) REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_ARTIST, "General", nullptr) == AG4_OK);
    if (by_key) {
        int64_t item = 0;
        REQUIRE(ag4_set_item_text(s.h.file, chunk, "TIT2", nullptr, nullptr, "Mine", &item, nullptr) == AG4_OK);
    } else {
        set(s.h, chunk, AG4_FIELD_TITLE, "Mine");
    }
    if (!field_first) REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_ARTIST, "General", nullptr) == AG4_OK);
    REQUIRE(good(save_with(s.h, AG4_OPT_SECONDARY_TAGS, policy)));
    const int64_t now = tag_of(s.h, {AG4_TAG_ID3V2_IN_CONTAINER});
    REQUIRE(now != 0);
    CHECK(tag_field(s.h, now, AG4_FIELD_TITLE) == "Mine");
    CHECK(tag_field(s.h, now, AG4_FIELD_ARTIST) == "General");
    const bool taken = !chunk_there || policy == AG4_SECONDARY_REMOVE;   // the values the caller does not name still come over (P1, E1)
    CHECK(tag_field(s.h, now, AG4_FIELD_COPYRIGHT) == (taken ? "Of the form" : "<NotFound>"));
}

// Random sets over several saves of one file: outer tags are made, changed and removed, the title inside the container changes in between.  The model of the test
// is the title each tag must read afterwards; the container keeps its bytes unless its own title changed, and the audio its digest.
TEST_CASE("flac, wav, aiff: random sets of outer tags over several saves", "[outer-tags][flac][wav][aiff][tag-edit]") {
    const int kind = GENERATE(0, 1, 2);
    const char* const name = kind == 0 ? "song.flac" : kind == 1 ? "song.wav" : "song.aiff";
    const Bytes container = kind == 0 ? flacwrite::flac_stream({flacwrite::fb::vorbis_comment("ref", {"TITLE=Inside"}), flacwrite::fb::padding(200)}) : form_of(kind == 1 ? Shape::Riff : Shape::Aiff);
    std::mt19937 rng(20261224u + static_cast<unsigned>(kind));
    const auto below = [&](uint32_t n) { return static_cast<uint32_t>(rng() % n); };
    int saves = 0, made = 0, removed = 0;
    for (int run = 0; run < 60; ++run) {
        CAPTURE(kind, run);
        std::string trace;
        const bool foreign = below(4) == 0;
        const Bytes tail = foreign ? Bytes(1 + below(60), std::byte{0x37}) : Bytes{};
        const TagFile s(cat(container, tail), name);
        const std::string before = digest(s.h);
        std::map<int, std::string> want;   // 0 ID3v2, 1 APE, 2 ID3v1: the title of the tag, absent without one
        std::string inside = kind == 0 ? "Inside" : "In the form";
        const auto find = [&](int slot) {
            return slot == 0 ? tag_of(s.h, {AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4}) : slot == 1 ? tag_of(s.h, {AG4_TAG_APE1, AG4_TAG_APE2}) : tag_of(s.h, {AG4_TAG_ID3V1});
        };
        const auto inner = [&] { return tag_of(s.h, {AG4_TAG_VORBIS_COMMENT, AG4_TAG_RIFF_INFO, AG4_TAG_AIFF_TEXT}); };
        for (int round = 0; round < 5; ++round) {
            for (int slot = kind == 0 ? 0 : 1; slot < 3; ++slot) {
                const uint32_t what = below(4);   // 0: nothing, 1: remove, 2: a new title, 3: remove and make anew (or make)
                if (what == 0) continue;
                int64_t id = want.count(slot) ? find(slot) : 0;
                REQUIRE((id != 0) == (want.count(slot) != 0));
                trace += " " + std::to_string(round) + ":" + std::to_string(slot) + "/" + std::to_string(what);
                if (id && (what == 1 || what == 3)) {
                    REQUIRE(ag4_remove_tag(s.h.file, id, nullptr) == AG4_OK);
                    want.erase(slot);
                    ++removed;
                    id = 0;
                }
                if (what == 1) continue;
                if (!id) {
                    const bool second = below(2) == 1;
                    id = add(s.h, slot == 0 ? (second ? AG4_TAG_ID3V2_4 : AG4_TAG_ID3V2_3) : slot == 1 ? (second ? AG4_TAG_APE1 : AG4_TAG_APE2) : AG4_TAG_ID3V1);
                    ++made;
                }
                const char fill = static_cast<char>('a' + below(26));   // one draw per statement: the order of evaluation is unspecified
                want[slot] = std::string(1 + below(30), fill);
                set(s.h, id, AG4_FIELD_TITLE, want[slot].c_str());
            }
            if (below(3) == 0) {
                const char fill = static_cast<char>('A' + below(26));
                inside = std::string(1 + below(250), fill);
                trace += " inside";
                set(s.h, inner(), AG4_FIELD_TITLE, inside.c_str());
            }
            INFO(trace);
            const ag4_status st = save(s.h);
            REQUIRE(good(st));
            ++saves;
            for (int slot = 0; slot < 3; ++slot) {
                const int64_t id = find(slot);
                REQUIRE((id != 0) == (want.count(slot) != 0));
                if (id) CHECK(tag_field(s.h, id, AG4_FIELD_TITLE) == want[slot]);
            }
            CHECK(tag_field(s.h, inner(), AG4_FIELD_TITLE) == inside);
            CHECK(digest(s.h) == before);
            if (want.empty()) {   // nothing but the container and the foreign bytes
                const Bytes now = s.contents();
                CHECK(slice(now, now.size() - tail.size(), tail.size()) == tail);
                if (trace.find("inside") == std::string::npos) CHECK(now == cat(container, tail));
            }
        }
    }
    CHECK(saves == 300);
    CHECK(made > 100);
    CHECK(removed > 60);
}

// ---- an ID3v2.4 tag at the end of the file, and an APE tag without a footer at the start (A4 and A5 of the audit of 2026-12-26)

namespace {

// `utf16`: as AG4 writes a new text by default (AG4_OPT_ID3V2_ENCODING), else UTF-8
Bytes title_frame(const std::string& title, bool utf16) {
    if (!utf16) return id3v2_builder::frame("TIT2", cat(id3v2_builder::b({3}), wc::mb::text(title)));
    Bytes data = id3v2_builder::b({1, 0xFF, 0xFE});
    for (const char c : title) data = cat(data, id3v2_builder::b({c, 0}));
    return id3v2_builder::frame("TIT2", data);
}

// The appended tag by the structure document of ID3v2.4: header, frames, a footer that repeats the header; no padding.
Bytes appended_tag(const std::string& title, bool utf16 = false) {
    const Bytes frames = title_frame(title, utf16);
    Bytes head = wc::mb::text("ID3");
    head = cat(head, id3v2_builder::b({4, 0, 0x10}));
    head = cat(head, id3v2_builder::synchsafe(static_cast<uint32_t>(frames.size())));
    Bytes foot = head;
    std::copy_n(wc::mb::text("3DI").begin(), 3, foot.begin());
    return cat(cat(head, frames), foot);
}

Bytes ape_block(uint32_t size, uint32_t flags) {
    Bytes b = wc::mb::text("APETAGEX");
    for (const uint32_t v : {uint32_t{2000}, size, uint32_t{1}, flags, uint32_t{0}, uint32_t{0}})
        for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
    return b;
}

Bytes title_item(const std::string& title) {
    Bytes b;
    for (const uint32_t v : {static_cast<uint32_t>(title.size()), uint32_t{0}})
        for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
    return cat(cat(cat(b, wc::mb::text("Title")), Bytes(1, std::byte{0})), wc::mb::text(title));
}

struct Carrier {
    const char* name;
    Bytes bytes;
};

std::vector<Carrier> carriers() {
    namespace rb = testsupport::riffb;
    return {{"song.mp3", wc::audio_10000()},
            {"song.flac", flac_song()},
            {"song.wav", rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::Chunk{"data", Bytes(4000, std::byte{1}), {}}})}};
}

}  // namespace

TEST_CASE("an appended ID3v2.4 tag is read, changed and removed where it stands (A4)", "[outer-tags][tag-edit][appended]") {
    for (const Carrier& c : carriers()) {
        INFO(c.name);
        const std::string plain = [&] {
            const TagFile s(c.bytes, c.name);
            return digest(s.h);
        }();
        const Bytes v1 = wc::id3v1_tag("Old", "A");
        const bool utf16 = GENERATE(false, true);
        const TagFile s(cat(cat(c.bytes, appended_tag("Appended", utf16)), v1), c.name);
        CHECK(digest(s.h) == plain);   // the tag is no audio
        const int64_t tag = tag_of(s.h, {AG4_TAG_ID3V2_4});
        ag4_tag_info info{};
        info.struct_size = sizeof info;
        REQUIRE(ag4_get_tag_info(s.h.file, tag, &info, nullptr) == AG4_OK);
        CHECK(info.offset == static_cast<int64_t>(c.bytes.size()));
        CHECK(info.length == static_cast<int64_t>(appended_tag("Appended", utf16).size()));
        CHECK(tag_field(s.h, tag, AG4_FIELD_TITLE) == "Appended");
        SECTION(std::string(c.name) + ": a longer title: the footer stays and no padding comes in") {
            set(s.h, tag, AG4_FIELD_TITLE, "A much longer title than before");
            REQUIRE(good(save(s.h)));
            CHECK(s.contents() == cat(cat(c.bytes, appended_tag("A much longer title than before", true)), v1));
            CHECK(messages(s.h).find("the footer of the ID3v2 tag was dropped") == std::string::npos);
            CHECK(digest(s.h) == plain);
        }
        if (utf16) SECTION(std::string(c.name) + ": a title of the same length is written in place") {
            set(s.h, tag, AG4_FIELD_TITLE, "Appendix");
            REQUIRE(good(save(s.h, AG4_WRITE_IN_PLACE_ONLY)));
            CHECK(s.contents() == cat(cat(c.bytes, appended_tag("Appendix", true)), v1));
        }
        SECTION(std::string(c.name) + ": removed") {
            REQUIRE(ag4_remove_tag(s.h.file, tag, nullptr) == AG4_OK);
            REQUIRE(good(save(s.h)));
            CHECK(s.contents() == cat(c.bytes, v1));
        }
        SECTION(std::string(c.name) + ": a new tag in front leaves it alone") {
            const int64_t front = add(s.h, AG4_TAG_ID3V2_3);
            set(s.h, front, AG4_FIELD_ARTIST, "New");
            REQUIRE(good(save(s.h)));
            const Bytes now = s.contents(), end = cat(appended_tag("Appended", utf16), v1);   // a WAV file takes the new tag as a chunk of the form
            CHECK(digest(s.h) == plain);
            REQUIRE(now.size() > end.size());
            CHECK(Bytes(now.end() - static_cast<std::ptrdiff_t>(end.size()), now.end()) == end);
        }
    }
}

namespace {
std::string title_of_file(const Handle& h) {
    std::array<char, 256> buf{};
    int32_t needed = 0;
    return ag4_get_field(h.file, AG4_FIELD_TITLE, buf.data(), static_cast<int32_t>(buf.size()), &needed, nullptr) == AG4_OK ? std::string(buf.data()) : std::string("<none>");
}
}  // namespace

TEST_CASE("ag4_set_field beside an appended ID3v2.4 tag writes a tag in front, which is read first (A4)", "[outer-tags][set-field][appended]") {
    const Bytes audio = wc::audio_10000();
    const TagFile s(cat(audio, appended_tag("Appended")), "song.mp3");
    REQUIRE(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    REQUIRE(good(save(s.h)));
    const Bytes now = s.contents(), end = cat(audio, appended_tag("Appended"));
    REQUIRE(now.size() > end.size());
    CHECK(Bytes(now.end() - static_cast<std::ptrdiff_t>(end.size()), now.end()) == end);
    CHECK(title_of_file(s.h) == "New");
    REQUIRE(ag4_remove_field(s.h.file, AG4_FIELD_TITLE, nullptr) == AG4_OK);
    REQUIRE(good(save(s.h)));
    CHECK(messages(s.h).find("the second ID3v2 tag was not changed") != std::string::npos);
    CHECK(title_of_file(s.h) == "Appended");
}

TEST_CASE("an APE tag at the start without a footer is read, and written with one (A5)", "[outer-tags][tag-edit][ape-start]") {
    const Bytes audio = wc::audio_10000();
    const Bytes item = title_item("Header only");
    const TagFile s(cat(cat(ape_block(static_cast<uint32_t>(item.size()), 0xE0000000u), item), audio), "song.mp3");
    const int64_t tag = ape_of(s.h);
    CHECK(tag_field(s.h, tag, AG4_FIELD_TITLE) == "Header only");
    CHECK(audio_bytes(s.h, s.contents()) == audio);
    SECTION("changed") {
        set(s.h, tag, AG4_FIELD_TITLE, "New");
        REQUIRE(good(save(s.h)));
        const Bytes now = title_item("New");
        const uint32_t size = static_cast<uint32_t>(now.size() + 32);
        CHECK(s.contents() == cat(cat(cat(ape_block(size, 0xA0000000u), now), ape_block(size, 0x80000000u)), audio));
    }
    SECTION("removed") {
        REQUIRE(ag4_remove_tag(s.h.file, tag, nullptr) == AG4_OK);
        REQUIRE(good(save(s.h)));
        CHECK(s.contents() == audio);
    }
}
