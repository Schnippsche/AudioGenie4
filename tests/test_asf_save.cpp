// SPDX-License-Identifier: LGPL-2.1-or-later
// Writing the tags of ASF files through the C API (step 10).  The expected files are those of tools/check/asf_write_reference.py
// (tests/data/asf_write/vectors.txt).
#include "catch2/catch_amalgamated.hpp"

#include "support/asf_calls.hpp"
#include "support/tag_save.hpp"

#include <ag4/ag4.h>

#include <initializer_list>
#include <map>
#include <string>
#include <utility>

namespace {

namespace av = testsupport::asfv;
using namespace tagsave;

struct Saved {
    ag4_status status = AG4_OK;
    std::string message;   // of the refusal
    int32_t kind = 0;
};
Saved save_with(const Handle& h, std::initializer_list<std::pair<int32_t, int64_t>> options = {}) {
    ag4_config* config = nullptr;
    REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
    for (const auto& [option, value] : options) REQUIRE(ag4_config_set_int(config, option, value, nullptr) == AG4_OK);
    ag4_call_options call{};
    call.struct_size = sizeof call;
    call.config = config;
    ag4_save_report report{};
    report.struct_size = sizeof report;
    ag4_error* e = nullptr;
    Saved s;
    s.status = ag4_save_changes(h.file, &call, &report, &e);
    if (e != nullptr) s.message = message_of(e);
    s.kind = report.strategy;
    ag4_config_free(config);
    return s;
}

}  // namespace

TEST_CASE("asf save: every case of the reference through the calls per tag", "[asf-write][api]") {
    std::map<std::string, Bytes> results;
    size_t saved = 0, refused = 0;
    for (const av::Case& c : av::vectors().cases) {
        INFO("case " << c.name << " " << c.input << " " << c.changes);
        const Bytes& b = c.input[0] == '=' ? results.at(c.input.substr(1)) : av::vectors().inputs.at(c.input);
        const TagFile f(b, "song.wma");
        Saved s;
        s.status = av::Calls(f.h).run(c.changes, &s.message);
        if (s.status == AG4_OK) s = save_with(f.h, {{AG4_OPT_PADDING_ASF, c.padding}, {AG4_OPT_WRITE, c.rebuild ? AG4_WRITE_ALWAYS_REBUILD : AG4_WRITE_AUTO}});
        INFO(s.message);
        if (c.result.starts_with("AG4_")) {
            CHECK(constant_name(s.status) == c.result);
            CHECK(f.contents() == b);
            ++refused;
            continue;
        }
        CHECK(constant_name(s.status) == "AG4_OK");
        CHECK(s.kind == (c.result == "in-place" ? AG4_SAVE_IN_PLACE : c.result == "rebuild" ? AG4_SAVE_REBUILD : AG4_SAVE_NONE));
        Bytes now = f.contents();
        CHECK(now.size() == c.length);
        CHECK(av::sha(now) == c.sha256);
        results[c.name] = std::move(now);
        ++saved;
    }
    CHECK(saved + refused == av::vectors().cases.size());
    CHECK(saved > 190);
    CHECK(refused > 30);
}

namespace {

const Bytes& input(const std::string& name) { return av::vectors().inputs.at(name); }
bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
int64_t add_tag(const Handle& h, int32_t type) {
    int64_t id = 0;
    REQUIRE(ag4_add_tag(h.file, type, &id, nullptr) == AG4_OK);
    return id;
}
void set_field(const Handle& h, int64_t tag, int32_t field, const std::string& value) { REQUIRE(ag4_set_tag_field(h.file, tag, field, value.c_str(), nullptr) == AG4_OK); }

}  // namespace

TEST_CASE("asf save: the tags around the objects", "[asf-write][api]") {
    const std::string name = GENERATE(as<std::string>{}, "plain", "windows", "behind", "two");
    INFO(name);
    const Bytes& b = input(name);
    const TagFile f(b, "song.wma");
    const int64_t ape = add_tag(f.h, AG4_TAG_APE2), last = add_tag(f.h, AG4_TAG_ID3V1);
    set_field(f.h, add_tag(f.h, AG4_TAG_ID3V2_4), AG4_FIELD_TITLE, "in front");
    set_field(f.h, ape, AG4_FIELD_TITLE, "behind");
    set_field(f.h, last, AG4_FIELD_TITLE, "last");
    const Saved first = save_with(f.h);
    INFO(first.message);
    REQUIRE(first.status == AG4_OK_WITH_WARNINGS);
    CHECK(has(messages(f.h), "many programs do not open an ASF file with an ID3v2 tag in front"));
    CHECK(has(messages(f.h), "may not find a tag behind the objects of an ASF file"));
    CHECK(tag_field(f.h, id3v2_of(f.h), AG4_FIELD_TITLE) == "in front");
    CHECK(tag_field(f.h, ape_of(f.h), AG4_FIELD_TITLE) == "behind");
    CHECK(tag_field(f.h, tag_of(f.h, {AG4_TAG_ID3V1}), AG4_FIELD_TITLE) == "last");
    for (const int64_t id : {id3v2_of(f.h), ape_of(f.h), tag_of(f.h, {AG4_TAG_ID3V1})}) REQUIRE(ag4_remove_tag(f.h.file, id, nullptr) == AG4_OK);
    REQUIRE(save_with(f.h).status == AG4_OK);
    CHECK(f.contents() == b);   // the File Size too
}

TEST_CASE("asf save: no new tag behind an unfinished recording", "[asf-write][api]") {
    const TagFile f(input("unfinished"), "live.wma");
    set_field(f.h, add_tag(f.h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "x");
    const Saved s = save_with(f.h);
    CHECK(s.status == AG4_UNSUPPORTED);
    CHECK(has(s.message, "Data Object has no end by its size"));
    CHECK(f.contents() == input("unfinished"));
}

TEST_CASE("asf save: what is refused at the call", "[asf-write][api]") {
    const TagFile f(input("windows"), "song.wma");
    int64_t id = 0;
    for (const int32_t type : {AG4_TAG_ASF_CONTENT, AG4_TAG_ASF_EXTENDED, AG4_TAG_ASF_METADATA, AG4_TAG_VORBIS_COMMENT, AG4_TAG_MP4_ILST})
        CHECK(ag4_add_tag(f.h.file, type, &id, nullptr) == AG4_UNSUPPORTED);
    const int64_t content = tag_of(f.h, {AG4_TAG_ASF_CONTENT}), extended = tag_of(f.h, {AG4_TAG_ASF_EXTENDED});
    const Bytes image = av::image("grey.png");
    CHECK(ag4_add_picture(f.h.file, content, AG4_PICTURE_FRONT_COVER, "", reinterpret_cast<const uint8_t*>(image.data()), static_cast<int32_t>(image.size()), &id, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_set_item_text(f.h.file, extended, "A", "a description", nullptr, "x", nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_set_item_text(f.h.file, extended, "", nullptr, nullptr, "x", nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(save_with(f.h).kind == AG4_SAVE_NONE);
    CHECK(f.contents() == input("windows"));

    const TagFile d(input("damaged"), "song.wma");   // G13
    CHECK(ag4_set_tag_field(d.h.file, tag_of(d.h, {AG4_TAG_ASF_EXTENDED}), AG4_FIELD_ALBUM, "x", nullptr) == AG4_UNSUPPORTED);
}

TEST_CASE("asf save: a picture with all that the format keeps of it", "[asf-write][api][picture]") {
    const int32_t type = GENERATE(as<int32_t>{}, AG4_TAG_ASF_EXTENDED, AG4_TAG_ASF_METADATA, AG4_TAG_ASF_METADATA_LIBRARY);
    const TagFile f(input("plain"), "song.wma");
    const Bytes image = av::image("bilevel.png"), other = av::image("baseline.jpg");
    const int64_t tag = add_tag(f.h, type);
    int64_t first = 0, second = 0;
    REQUIRE(ag4_add_picture(f.h.file, tag, AG4_PICTURE_ARTIST, "the \xC3\xA4rtist", reinterpret_cast<const uint8_t*>(image.data()), static_cast<int32_t>(image.size()), &first, nullptr) == AG4_OK);
    REQUIRE(ag4_add_picture(f.h.file, tag, AG4_PICTURE_FRONT_COVER, "", reinterpret_cast<const uint8_t*>(other.data()), static_cast<int32_t>(other.size()), &second, nullptr) == AG4_OK);
    REQUIRE(save_with(f.h).status == AG4_OK);
    const std::vector<pictest::Pic> pictures = pictest::read_pictures(f.h.file);
    REQUIRE(pictures.size() == 2);
    CHECK(pictures[0].data == image);
    CHECK(pictures[0].type == AG4_PICTURE_ARTIST);
    CHECK(pictures[0].description == "the \xC3\xA4rtist");
    CHECK(pictures[0].mime == "image/png");
    CHECK(pictures[1].data == other);
    REQUIRE(ag4_remove_picture(f.h.file, pictures[0].id, nullptr) == AG4_OK);
    REQUIRE(save_with(f.h).status == AG4_OK);
    REQUIRE(pictest::read_pictures(f.h.file).size() == 1);
    CHECK(pictest::read_pictures(f.h.file)[0].data == other);
}

TEST_CASE("asf save: a field that another object shows first is told", "[asf-write][api]") {
    const TagFile f(input("plain"), "song.wma");
    set_field(f.h, add_tag(f.h, AG4_TAG_ASF_EXTENDED), AG4_FIELD_GENRE, "Jazz");
    REQUIRE(save_with(f.h).status == AG4_OK);
    CHECK_FALSE(has(messages(f.h), "is read first"));
    set_field(f.h, add_tag(f.h, AG4_TAG_ASF_METADATA_LIBRARY), AG4_FIELD_GENRE, "Folk");
    REQUIRE(save_with(f.h).status == AG4_OK);
    CHECK(has(messages(f.h), "the Extended Content Description Object holds the field Genre too, and is read first"));
}

TEST_CASE("asf save: a field that another object of the same kind shows first is told", "[asf-write][api]") {
    const TagFile f(input("two"), "song.wma");
    std::vector<int64_t> content;
    for (const ag4::TagInstance& t : f.h.file->model.tags)
        if (t.type == ag4::TagType::AsfContent) content.push_back(static_cast<int64_t>(t.id));
    REQUIRE(content.size() == 2);
    set_field(f.h, content[1], AG4_FIELD_TITLE, "New");
    REQUIRE(save_with(f.h).status == AG4_OK);
    CHECK(has(messages(f.h), "another Content Description Object holds the field Title too, and is read first"));
    content.clear();
    for (const ag4::TagInstance& t : f.h.file->model.tags)
        if (t.type == ag4::TagType::AsfContent) content.push_back(static_cast<int64_t>(t.id));
    set_field(f.h, content[1], AG4_FIELD_TITLE, "Newer");
    const bool both = GENERATE(false, true);
    if (both) set_field(f.h, content[0], AG4_FIELD_TITLE, "Newest");
    else REQUIRE(ag4_remove_tag(f.h.file, content[0], nullptr) == AG4_OK);
    REQUIRE(save_with(f.h).status == AG4_OK);
    CHECK_FALSE(has(messages(f.h), "is read first"));
}

TEST_CASE("asf save: a signature is told of when only the file size in the header follows", "[asf-write][api]") {
    const TagFile f(input("protected"), "song.wma");
    set_field(f.h, add_tag(f.h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "x");
    CHECK(save_with(f.h).status == AG4_OK_WITH_WARNINGS);
    CHECK(has(messages(f.h), "digital signature"));
}

TEST_CASE("asf save: a signed file is written, with a warning", "[asf-write][api]") {
    const TagFile f(input("protected"), "song.wma");
    set_field(f.h, tag_of(f.h, {AG4_TAG_ASF_CONTENT}), AG4_FIELD_TITLE, "x");
    CHECK(save_with(f.h).status == AG4_OK_WITH_WARNINGS);
    CHECK(has(messages(f.h), "digital signature"));
    set_field(f.h, tag_of(f.h, {AG4_TAG_ASF_CONTENT}), AG4_FIELD_TITLE, "x");   // changes nothing: the signature holds
    CHECK(save_with(f.h).status == AG4_OK);
}

TEST_CASE("asf save: a wrong number of objects keeps its difference, inside its field", "[asf-write][api]") {
    const uint8_t stated = GENERATE(uint8_t{0}, uint8_t{0xFF});
    Bytes b = input("plain");
    for (size_t i = 24; i < 28; ++i) b[i] = std::byte{stated};
    const TagFile f(b, "song.wma");
    set_field(f.h, add_tag(f.h, AG4_TAG_ASF_CONTENT), AG4_FIELD_TITLE, "x");   // an object and the room behind it more
    REQUIRE(save_with(f.h).status == AG4_OK);
    CHECK(f.contents()[24] == (stated == 0 ? std::byte{2} : std::byte{0xFF}));
    REQUIRE(ag4_remove_tag(f.h.file, tag_of(f.h, {AG4_TAG_ASF_CONTENT}), nullptr) == AG4_OK);
    REQUIRE(save_with(f.h, {{AG4_OPT_PADDING_ASF, 0}, {AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD}}).status == AG4_OK);
    CHECK(f.contents().size() == b.size());
}

TEST_CASE("asf save: no new tag behind an index that was cut", "[asf-write][api]") {
    Bytes b = input("plain");
    const uint8_t index[] = {0x90, 0x08, 0x00, 0x33, 0xB1, 0xE5, 0xCF, 0x11, 0x89, 0xF4, 0x00, 0xA0, 0xC9, 0x03, 0x49, 0xCB, 100, 0, 0, 0, 0, 0, 0, 0};   // 100 bytes, of which 24 are there
    for (const uint8_t v : index) b.push_back(static_cast<std::byte>(v));
    const TagFile f(b, "song.wma");
    set_field(f.h, add_tag(f.h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "x");
    const Saved s = save_with(f.h);
    CHECK(s.status == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(has(s.message, "a part of one that was cut"));
    CHECK(f.contents() == b);
}

TEST_CASE("asf save: in place only", "[asf-write][api]") {
    const TagFile f(input("windows"), "song.wma");
    const int64_t content = tag_of(f.h, {AG4_TAG_ASF_CONTENT});
    set_field(f.h, content, AG4_FIELD_TITLE, std::string(5000, 'x'));
    CHECK(save_with(f.h, {{AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY}}).status == AG4_UNSUPPORTED);
    CHECK(f.contents() == input("windows"));
    REQUIRE(ag4_remove_tag(f.h.file, content, nullptr) == AG4_OK);
    const Saved s = save_with(f.h, {{AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY}});
    CHECK(s.status == AG4_OK);
    CHECK(s.kind == AG4_SAVE_IN_PLACE);
}

TEST_CASE("asf save: a tag at the end whose text reads as an object is still a tag", "[asf-write][api]") {
    // bytes 16 to 23 of an ID3v1 tag, a part of the title, are where an object has its size: 24 to 128 there make the tag fit as an object
    Bytes tag(128, std::byte{0});
    tag[0] = std::byte{'T'}, tag[1] = std::byte{'A'}, tag[2] = std::byte{'G'};
    tag[3] = std::byte{'a'};
    tag[16] = std::byte{128};
    const TagFile f(cat(input("plain"), tag), "song.wma");
    REQUIRE(tag_of(f.h, {AG4_TAG_ID3V1}) != 0);
    set_field(f.h, tag_of(f.h, {AG4_TAG_ASF_CONTENT, AG4_TAG_ID3V1}), AG4_FIELD_ARTIST, "x");
    CHECK(save_with(f.h).status == AG4_OK);
    CHECK(tag_of(f.h, {AG4_TAG_ID3V1}) != 0);
}
