// SPDX-License-Identifier: LGPL-2.1-or-later
// Pictures in MP4 files (step 8a, Task 6): the covers of the iTunes metadata through the picture calls and by their bytes.  The files are those of
// tools/check/mp4_reference.py (tests/data/mp4_write/vectors.txt), the images those of tests/data/images (written by Pillow); the expected `data` atoms are put
// together here by hand.  The vectors' cover cases run in test_mp4_ilst_write.cpp (the codec) and test_mp4_save.cpp (the whole file).
#include "catch2/catch_amalgamated.hpp"

#include "session/file.hpp"
#include "support/mp4_vectors.hpp"
#include "support/tag_save.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <string>
#include <vector>

namespace {

namespace mv = testsupport::mp4v;
namespace mb = testsupport::mp4b;
using namespace tagsave;
using pictest::image;
using pictest::mime_of;

const Bytes& input(const std::string& name) { return mv::vectors().inputs.at(name); }
bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

Bytes data_atom(uint32_t type, const Bytes& value) { return mb::box("data", mb::cat({mb::u32(type), mb::u32(0), value})); }
// The `covr` box with these atoms, and whether the file holds exactly it.
Bytes covr(std::initializer_list<Bytes> atoms) { return mb::box("covr", mb::cat(atoms)); }
bool holds(const Bytes& file, const Bytes& part) { return std::search(file.begin(), file.end(), part.begin(), part.end()) != file.end(); }
bool holds_covr(const Bytes& file) { return holds(file, mb::text("covr")); }

int64_t ilst_of(const Handle& h) { return tag_of(h, {AG4_TAG_MP4_ILST}); }

std::string taken(ag4_error* e) { return e ? message_of(e) : std::string(); }

struct Result {
    ag4_status status = AG4_OK;
    int64_t id = 0;
    std::string message;
};

Result add(const Handle& h, const Bytes& data, int32_t type = AG4_PICTURE_FRONT_COVER, const char* description = nullptr, const char* mime = nullptr) {
    Result r;
    ag4_error* e = nullptr;
    r.status = ag4_add_picture_as(h.file, ilst_of(h), type, mime, description, -1, -1, -1, -1, reinterpret_cast<const uint8_t*>(data.data()), static_cast<int32_t>(data.size()), &r.id, &e);
    r.message = taken(e);
    return r;
}

int64_t added(const Handle& h, const Bytes& data) {
    const Result r = add(h, data);
    INFO(r.message);
    REQUIRE(r.status == AG4_OK);
    return r.id;
}

Result set_bytes(const Handle& h, const Bytes& data) {
    Result r;
    ag4_error* e = nullptr;
    r.status = ag4_set_item_bytes(h.file, ilst_of(h), "covr", nullptr, reinterpret_cast<const uint8_t*>(data.data()), static_cast<int32_t>(data.size()), &r.id, &e);
    r.message = taken(e);
    return r;
}

struct Cover {
    int64_t id = 0, item = 0;
    int32_t type = 0, format = 0;
    std::string mime;
};

std::vector<Cover> covers(const Handle& h) {
    int32_t n = 0;
    REQUIRE(ag4_list_pictures(h.file, nullptr, 0, &n, nullptr) == AG4_OK);
    std::vector<int64_t> ids(static_cast<size_t>(n));
    if (n > 0) REQUIRE(ag4_list_pictures(h.file, ids.data(), n, &n, nullptr) == AG4_OK);
    std::vector<Cover> out;
    for (const int64_t id : ids) {
        ag4_picture_info info{};
        info.struct_size = sizeof info;
        REQUIRE(ag4_get_picture_info(h.file, id, &info, nullptr) == AG4_OK);
        std::array<char, 64> mime{};
        int32_t needed = 0;
        REQUIRE(ag4_get_picture_string(h.file, id, AG4_PICTURE_TEXT_MIME, mime.data(), static_cast<int32_t>(mime.size()), &needed, nullptr) == AG4_OK);
        out.push_back(Cover{id, info.item_id, info.type, info.image_format, std::string(mime.data())});
    }
    return out;
}

struct Limit {
    ag4_config* config = nullptr;
    ag4_call_options call{};
    explicit Limit(int64_t pictures) {
        REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
        REQUIRE(ag4_config_set_int(config, AG4_OPT_MAX_PICTURES_PER_FILE, pictures, nullptr) == AG4_OK);
        call.struct_size = sizeof call;
        call.config = config;
    }
    Limit(const Limit&) = delete;
    Limit& operator=(const Limit&) = delete;
    ~Limit() { ag4_config_free(config); }
};

struct Opened {   // a file opened with a limit of pictures
    testsupport::TempDir dir;
    std::filesystem::path local;
    Handle h;
    Opened(const Bytes& bytes, const Limit& limit) : local(dir.path() / "song.m4a") {
        testsupport::write_file(local, bytes);
        REQUIRE(ag4_open(testsupport::utf8(local).c_str(), &limit.call, &h.file, nullptr) == AG4_OK);
    }
};

}  // namespace

TEST_CASE("mp4 pictures: the first cover makes covr, the next stand behind it, removals leave the others", "[mp4-write][picture]") {
    const Bytes jpeg = image("baseline.jpg"), png = image("rgb.png");
    const TagFile f(input("front_room"), "song.m4a");
    REQUIRE_FALSE(holds_covr(input("front_room")));
    added(f.h, jpeg);
    REQUIRE(save(f.h) == AG4_OK);
    CHECK(holds(f.contents(), covr({data_atom(13, jpeg)})));
    added(f.h, png);
    REQUIRE(save(f.h) == AG4_OK);
    CHECK(holds(f.contents(), covr({data_atom(13, jpeg), data_atom(14, png)})));
    std::vector<Cover> now = covers(f.h);
    REQUIRE(now.size() == 2);
    REQUIRE(ag4_remove_picture(f.h.file, now[0].id, nullptr) == AG4_OK);
    CHECK(ag4_remove_picture(f.h.file, now[0].id, nullptr) == AG4_NOT_FOUND);
    REQUIRE(save(f.h) == AG4_OK);
    CHECK(holds(f.contents(), covr({data_atom(14, png)})));
    now = covers(f.h);
    REQUIRE(now.size() == 1);
    REQUIRE(ag4_remove_item(f.h.file, now[0].item, nullptr) == AG4_OK);
    REQUIRE(save(f.h) == AG4_OK);
    CHECK_FALSE(holds_covr(f.contents()));
    CHECK(covers(f.h).empty());
    CHECK(tag_field(f.h, ilst_of(f.h), AG4_FIELD_TITLE) == "Old title");
}

TEST_CASE("mp4 pictures: JPEG, PNG and BMP by their type number, another format without one and an info", "[mp4-write][picture]") {
    struct Case {
        const char* name;
        const char* mime;   // what the caller names
        uint32_t type;
        int32_t format;
    };
    const Case c = GENERATE(Case{"baseline.jpg", nullptr, 13, AG4_IMAGE_JPEG}, Case{"rgb.png", nullptr, 14, AG4_IMAGE_PNG}, Case{"rgba.bmp", nullptr, 27, AG4_IMAGE_BMP},
                            Case{"lossy.webp", "image/webp", 0, AG4_IMAGE_WEBP}, Case{"palette.gif", nullptr, 0, AG4_IMAGE_GIF});
    INFO(c.name);
    const Bytes data = image(c.name);
    const TagFile f(input("front_noroom"), "song.m4a");
    const Result r = add(f.h, data, AG4_PICTURE_FRONT_COVER, "", c.mime);
    REQUIRE(r.status == AG4_OK);
    REQUIRE(save(f.h) == AG4_OK);
    CHECK(holds(f.contents(), covr({data_atom(c.type, data)})));
    const std::string told = messages(f.h);
    INFO(told);
    CHECK(has(told, "type numbers only for JPEG, PNG and BMP") == (c.type == 0));
    CHECK(has(told, "what the caller gave was left out") == (c.mime != nullptr));
    CHECK_FALSE(has(told, "not recognised"));
    const std::vector<Cover> now = covers(f.h);
    REQUIRE(now.size() == 1);
    CHECK(now[0].type == AG4_PICTURE_FRONT_COVER);
    CHECK(now[0].format == c.format);
    CHECK(now[0].mime == mime_of(c.format));
}

TEST_CASE("mp4 pictures: bytes of no known format are written without a type", "[mp4-write][picture]") {
    const Bytes data = mb::text("no image at all");
    const TagFile f(input("front_room"), "song.m4a");
    added(f.h, data);
    REQUIRE(save(f.h) == AG4_OK);
    CHECK(holds(f.contents(), covr({data_atom(0, data)})));
    CHECK(has(messages(f.h), "type numbers only for"));
}

TEST_CASE("mp4 pictures: a picture type, a description, a link and texts are refused", "[mp4-write][picture]") {
    const Bytes jpeg = image("baseline.jpg");
    const TagFile f(input("front_room"), "song.m4a");
    for (const int32_t type : {AG4_PICTURE_OTHER, AG4_PICTURE_BACK_COVER, AG4_PICTURE_FILE_ICON_32}) {
        const Result r = add(f.h, jpeg, type);
        CHECK(r.status == AG4_UNSUPPORTED);
        CHECK(has(r.message, "no field for a picture type"));
    }
    const Result described = add(f.h, jpeg, AG4_PICTURE_FRONT_COVER, "front");
    CHECK(described.status == AG4_UNSUPPORTED);
    CHECK(has(described.message, "no place for the description"));
    const Result link = add(f.h, mb::text("http://example.org/c.jpg"), AG4_PICTURE_FRONT_COVER, nullptr, "-->");
    CHECK(link.status == AG4_UNSUPPORTED);
    CHECK(has(link.message, "link"));
    CHECK(ag4_set_item_text(f.h.file, ilst_of(f.h), "covr", nullptr, nullptr, "x", nullptr, nullptr) == AG4_UNSUPPORTED);
    const int64_t id = added(f.h, jpeg);
    CHECK(ag4_replace_item_text(f.h.file, id, "x", nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_append_item_text(f.h.file, id, "x", nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_remove_picture(f.h.file, id, nullptr) == AG4_OK);
    CHECK(ag4_remove_picture(f.h.file, id, nullptr) == AG4_NOT_FOUND);
    REQUIRE(save(f.h) == AG4_OK);
    CHECK((f.contents() == input("front_room")));

    const TagFile damaged(input("damaged_ilst"), "song.m4a");
    const Result r = add(damaged.h, jpeg);
    CHECK(r.status == AG4_UNSUPPORTED);
    CHECK(has(r.message, "damaged"));
}

TEST_CASE("mp4 pictures: the message of a tag that takes none names the iTunes metadata", "[mp4-write][picture]") {
    const TagFile f(input("front_room"), "song.m4a");
    int64_t v1 = 0;
    REQUIRE(ag4_add_tag(f.h.file, AG4_TAG_ID3V1, &v1, nullptr) == AG4_OK);
    const Bytes jpeg = image("baseline.jpg");
    ag4_error* e = nullptr;
    CHECK(ag4_add_picture(f.h.file, v1, AG4_PICTURE_FRONT_COVER, nullptr, reinterpret_cast<const uint8_t*>(jpeg.data()), static_cast<int32_t>(jpeg.size()), nullptr, &e) == AG4_UNSUPPORTED);
    const std::string message = taken(e);
    CHECK(has(message, "an MP4 file"));
    CHECK(has(message, "AG4_TAG_MP4_ILST"));
}

TEST_CASE("mp4 pictures: MaxPicturesPerFile counts the covers, one written again by its bytes once", "[mp4-write][picture]") {
    const Bytes jpeg = image("baseline.jpg"), png = image("rgb.png");
    const Limit none(0), one(1), two(2);
    const Opened empty(input("front_room"), none);
    CHECK(add(empty.h, jpeg).status == AG4_LIMIT_EXCEEDED);
    CHECK(set_bytes(empty.h, jpeg).status == AG4_LIMIT_EXCEEDED);

    const TagFile made(input("front_room"), "song.m4a");
    added(made.h, jpeg);
    REQUIRE(save(made.h) == AG4_OK);
    const Opened f(made.contents(), one);
    CHECK(add(f.h, png).status == AG4_LIMIT_EXCEEDED);
    REQUIRE(set_bytes(f.h, png).status == AG4_OK);       // the cover of the file, not a second one
    REQUIRE(set_bytes(f.h, jpeg).status == AG4_OK);
    CHECK(add(f.h, png).status == AG4_LIMIT_EXCEEDED);
    CHECK(ag4_save_changes(f.h.file, &one.call, nullptr, nullptr) == AG4_OK);

    const Opened both(made.contents(), two);
    added(both.h, png);
    CHECK(add(both.h, png).status == AG4_LIMIT_EXCEEDED);
    CHECK(ag4_save_changes(both.h.file, &one.call, nullptr, nullptr) == AG4_LIMIT_EXCEEDED);   // checked again with the limit of the save
}

TEST_CASE("mp4 pictures: the raw bytes of a cover", "[mp4-write][picture]") {
    const Bytes jpeg = image("baseline.jpg"), png = image("rgb.png");
    const TagFile f(input("front_room"), "song.m4a");

    // a new one has no type (S4) and is removed with the ID the call gave
    const Result made = set_bytes(f.h, jpeg);
    REQUIRE(made.status == AG4_OK);
    REQUIRE(ag4_remove_picture(f.h.file, made.id, nullptr) == AG4_OK);
    REQUIRE(save(f.h) == AG4_OK);
    CHECK_FALSE(holds_covr(f.contents()));
    REQUIRE(set_bytes(f.h, jpeg).status == AG4_OK);
    REQUIRE(save(f.h) == AG4_OK);
    CHECK(holds(f.contents(), covr({data_atom(0, jpeg)})));

    // an existing one keeps its type; with a second cover only the first changes, with a warning
    added(f.h, png);
    REQUIRE(save(f.h) == AG4_OK);
    std::vector<Cover> now = covers(f.h);
    REQUIRE(now.size() == 2);
    const Result changed = set_bytes(f.h, png);
    REQUIRE(changed.status == AG4_OK);
    CHECK(changed.id == now[0].item);
    REQUIRE(save(f.h) == AG4_OK_WITH_WARNINGS);
    CHECK(holds(f.contents(), covr({data_atom(0, png), data_atom(14, png)})));
    CHECK(has(messages(f.h), "only the first was changed"));

    // and is removed by ag4_remove_picture with the item ID
    now = covers(f.h);
    const Result again = set_bytes(f.h, jpeg);
    REQUIRE(ag4_remove_picture(f.h.file, again.id, nullptr) == AG4_OK);
    REQUIRE(save(f.h) == AG4_OK_WITH_WARNINGS);
    CHECK(holds(f.contents(), covr({data_atom(14, png)})));
}

TEST_CASE("mp4 pictures: added, written again and removed in one set", "[mp4-write][picture]") {
    const Bytes jpeg = image("baseline.jpg"), png = image("rgb.png"), bmp = image("rgba.bmp");
    const TagFile f(input("front_room"), "song.m4a");
    const int64_t a = added(f.h, jpeg);
    added(f.h, png);
    const Result over = set_bytes(f.h, bmp);   // the first cover: the one added first
    REQUIRE(over.status == AG4_OK);
    CHECK(over.id == a);
    // the bytes go with the picture they were written over: the second one is not touched
    REQUIRE(ag4_remove_picture(f.h.file, a, nullptr) == AG4_OK);
    CHECK(ag4_remove_item(f.h.file, a, nullptr) == AG4_NOT_FOUND);
    REQUIRE(save(f.h) == AG4_OK);
    CHECK(holds(f.contents(), covr({data_atom(14, png)})));
    CHECK(covers(f.h).size() == 1);

    // over a cover of the file, then another one added and withdrawn
    REQUIRE(set_bytes(f.h, bmp).status == AG4_OK);
    const int64_t c = added(f.h, jpeg);
    REQUIRE(ag4_remove_item(f.h.file, c, nullptr) == AG4_OK);
    REQUIRE(save(f.h) == AG4_OK);
    CHECK(holds(f.contents(), covr({data_atom(14, bmp)})));
}

TEST_CASE("mp4 pictures: in a new ilst", "[mp4-write][picture]") {
    const Bytes jpeg = image("baseline.jpg"), png = image("rgb.png");
    const Bytes b = input("front_noroom-bare");
    const TagFile f(b, "song.m4a");
    int64_t tag = 0;
    REQUIRE(ag4_add_tag(f.h.file, AG4_TAG_MP4_ILST, &tag, nullptr) == AG4_OK);
    const auto put = [&](const Bytes& data) {
        int64_t id = 0;
        REQUIRE(ag4_add_picture(f.h.file, tag, AG4_PICTURE_FRONT_COVER, nullptr, reinterpret_cast<const uint8_t*>(data.data()), static_cast<int32_t>(data.size()), &id, nullptr) == AG4_OK);
        return id;
    };
    const int64_t a = put(jpeg);
    put(png);
    REQUIRE(ag4_remove_picture(f.h.file, a, nullptr) == AG4_OK);
    REQUIRE(save(f.h) == AG4_OK);
    CHECK(holds(f.contents(), covr({data_atom(14, png)})));
    CHECK(covers(f.h).size() == 1);

    const TagFile none(b, "song.m4a");
    REQUIRE(ag4_add_tag(none.h.file, AG4_TAG_MP4_ILST, &tag, nullptr) == AG4_OK);
    int64_t id = 0;
    REQUIRE(ag4_add_picture(none.h.file, tag, AG4_PICTURE_FRONT_COVER, nullptr, reinterpret_cast<const uint8_t*>(jpeg.data()), static_cast<int32_t>(jpeg.size()), &id, nullptr) == AG4_OK);
    REQUIRE(ag4_remove_picture(none.h.file, id, nullptr) == AG4_OK);
    REQUIRE(save(none.h) == AG4_OK);
    CHECK((none.contents() == b));
}
