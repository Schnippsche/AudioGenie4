// SPDX-License-Identifier: LGPL-2.1-or-later
// Pictures through the ABI.  The cover of with_cover.mp3 is AG3's fixture cover_64x64.jpg (a JPEG of 64 x 64 RGB pixels as Pillow reads it);
// the other pictures are the Pillow images of tests/data/images, put into ID3v2 frames built by hand; the zlib stream of the compressed
// picture is a stored block (RFC 1951 3.2.4) with its Adler-32 (RFC 1950) written out here.
#include "catch2/catch_amalgamated.hpp"

#include "support/flac_builder.hpp"
#include "support/id3v2_builder.hpp"
#include "support/memory_io.hpp"
#include "support/mpeg_builder.hpp"

#include <ag4/ag4.h>

#include <fstream>
#include <string>
#include <vector>

using namespace testsupport;
namespace mb = testsupport::mpegb;
namespace ib = id3v2_builder;
using Bytes = std::vector<std::byte>;

namespace {

struct Handle {
    ag4_file* file = nullptr;
    ~Handle() { ag4_close(file); }
};

Bytes read_all(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in);
    const std::vector<char> c((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Bytes b;
    for (char x : c) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(x)));
    return b;
}

Bytes image(const std::string& name) { return read_all(std::string(AG4_TEST_DATA_DIR) + "/images/" + name); }

struct Opened {
    MemoryStream stream;
    ag4_io io{};
    Handle h;
    explicit Opened(Bytes data, const ag4_config* config = nullptr, const char* extension = "mp3") {
        stream.data = std::move(data);
        io = memory_io(stream, extension);
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.io = &io;
        o.config = config;
        REQUIRE(ag4_open(nullptr, &o, &h.file, nullptr) == AG4_OK);
    }
};

std::vector<int64_t> pictures(const ag4_file* f) {
    int32_t count = 0;
    REQUIRE(ag4_list_pictures(f, nullptr, 0, &count, nullptr) == AG4_OK);
    std::vector<int64_t> ids(static_cast<size_t>(count));
    REQUIRE(ag4_list_pictures(f, ids.data(), count, &count, nullptr) == AG4_OK);
    return ids;
}

ag4_picture_info info_of(const ag4_file* f, int64_t id) {
    ag4_picture_info p{};
    p.struct_size = sizeof p;
    REQUIRE(ag4_get_picture_info(f, id, &p, nullptr) == AG4_OK);
    return p;
}

std::string text_of(const ag4_file* f, int64_t id, int32_t which) {
    int32_t needed = 0;
    REQUIRE(ag4_get_picture_string(f, id, which, nullptr, 0, &needed, nullptr) == AG4_OK);
    std::string s(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_picture_string(f, id, which, s.data(), needed, &needed, nullptr) == AG4_OK);
    s.resize(static_cast<size_t>(needed) - 1);
    return s;
}

Bytes bytes_of(const ag4_file* f, int64_t id) {
    int32_t needed = 0;
    REQUIRE(ag4_read_picture(f, id, nullptr, nullptr, 0, &needed, nullptr) == AG4_OK);
    std::vector<uint8_t> buf(static_cast<size_t>(needed));
    REQUIRE(ag4_read_picture(f, id, nullptr, buf.data(), needed, &needed, nullptr) == AG4_OK);
    Bytes out;
    for (uint8_t x : buf) out.push_back(static_cast<std::byte>(x));
    return out;
}

Bytes apic(const std::string& mime, int type, const std::string& description, const Bytes& data) {
    return mb::cat({ib::b({0}), mb::text(mime), ib::b({0, type}), mb::text(description), ib::b({0}), data});
}

// A zlib stream with one stored block (RFC 1950 and RFC 1951 3.2.4).
Bytes zlib_stored(const Bytes& data) {
    Bytes z = ib::b({0x78, 0x01, 0x01});
    const auto len = static_cast<uint16_t>(data.size());
    const auto nlen = static_cast<uint16_t>(~len);
    ib::put(z, ib::b({len & 0xFF, len >> 8, nlen & 0xFF, nlen >> 8}));
    ib::put(z, data);
    uint32_t a = 1, s = 0;
    for (std::byte x : data) {
        a = (a + static_cast<uint32_t>(x)) % 65521;
        s = (s + a) % 65521;
    }
    ib::put(z, ib::be32((s << 16) | a));
    return z;
}

}  // namespace

TEST_CASE("pictures: the cover of with_cover.mp3") {
    Handle h;
    REQUIRE(ag4_open((std::string(AG4_TEST_DATA_DIR) + "/mp3/with_cover.mp3").c_str(), nullptr, &h.file, nullptr) == AG4_OK);
    const std::vector<int64_t> ids = pictures(h.file);
    REQUIRE(ids.size() == 1);
    const ag4_picture_info p = info_of(h.file, ids[0]);
    CHECK(p.type == AG4_PICTURE_OTHER);
    CHECK(p.image_format == AG4_IMAGE_JPEG);
    CHECK(p.width == 64);
    CHECK(p.height == 64);
    CHECK(p.depth == 24);
    CHECK(p.linked == 0);
    CHECK(p.size == 248);
    CHECK(p.tag_id == 1);
    CHECK(text_of(h.file, ids[0], AG4_PICTURE_TEXT_MIME) == "image/jpeg");
    CHECK(text_of(h.file, ids[0], AG4_PICTURE_TEXT_DESCRIPTION).empty());
    CHECK(text_of(h.file, ids[0], AG4_PICTURE_TEXT_LINK).empty());
    CHECK(bytes_of(h.file, ids[0]) == read_all(std::string(AG4_TEST_DATA_DIR) + "/images/cover_64x64.jpg"));
    ag4_item_info item{};
    item.struct_size = sizeof item;
    REQUIRE(ag4_get_item_info(h.file, p.item_id, &item, nullptr) == AG4_OK);
    CHECK(item.kind == AG4_ITEM_PICTURE);
}

TEST_CASE("pictures: formats, a JPEG behind a long EXIF segment, a compressed picture, the format read once") {
    const Bytes png = image("rgba.png");
    const Bytes exif = image("exif.jpg");
    const Bytes webp = image("lossless.webp");
    Bytes frames = ib::frame("APIC", apic("image/png", 3, "Vorne", png));
    ib::put(frames, ib::frame("APIC", apic("image/jpeg", 4, "Hinten", exif)));
    ib::put(frames, ib::frame("APIC", mb::cat({ib::synchsafe(static_cast<uint32_t>(apic("image/webp", 6, "Medium", webp).size())),
                                               zlib_stored(apic("image/webp", 6, "Medium", webp))}),
                              0x0009));
    Opened o(mb::cat({ib::tag_bytes(4, 0, frames), mb::cbr(40, mb::FrameSpec{})}));
    const std::vector<int64_t> ids = pictures(o.h.file);
    REQUIRE(ids.size() == 3);
    const int reads_before = o.stream.reads.load();
    const ag4_picture_info a = info_of(o.h.file, ids[0]);
    CHECK(a.image_format == AG4_IMAGE_PNG);
    CHECK(a.width == 9);
    CHECK(a.height == 11);
    CHECK(a.depth == 32);
    CHECK(a.type == AG4_PICTURE_FRONT_COVER);
    const int reads_after = o.stream.reads.load();
    CHECK(reads_after > reads_before);
    (void)info_of(o.h.file, ids[0]);
    CHECK(o.stream.reads.load() == reads_after);   // kept: not read twice
    const ag4_picture_info b = info_of(o.h.file, ids[1]);
    CHECK(b.image_format == AG4_IMAGE_JPEG);
    CHECK(b.width == 40);
    CHECK(b.height == 30);
    CHECK(b.size == static_cast<int64_t>(exif.size()));
    const ag4_picture_info c = info_of(o.h.file, ids[2]);
    CHECK(c.image_format == AG4_IMAGE_WEBP);
    CHECK(c.width == 14);
    CHECK(c.height == 3000);
    CHECK(c.depth == 32);
    CHECK(text_of(o.h.file, ids[2], AG4_PICTURE_TEXT_DESCRIPTION) == "Medium");
    CHECK(bytes_of(o.h.file, ids[0]) == png);
    CHECK(bytes_of(o.h.file, ids[1]) == exif);
    CHECK(bytes_of(o.h.file, ids[2]) == webp);
}

TEST_CASE("pictures: a linked picture is reported, its target is never read") {
    Opened o(mb::cat({ib::tag_bytes(4, 0, ib::frame("APIC", apic("-->", 3, "", mb::text("C:\\bilder\\vorne.jpg")))), mb::cbr(40, mb::FrameSpec{})}));
    const std::vector<int64_t> ids = pictures(o.h.file);
    REQUIRE(ids.size() == 1);
    const int reads = o.stream.reads.load();
    const ag4_picture_info p = info_of(o.h.file, ids[0]);
    CHECK(o.stream.reads.load() == reads);   // no access to the file, let alone to the target
    CHECK(p.linked == 1);
    CHECK(p.image_format == AG4_IMAGE_LINK);
    CHECK(p.size == 0);
    CHECK(text_of(o.h.file, ids[0], AG4_PICTURE_TEXT_LINK) == "C:\\bilder\\vorne.jpg");
    int32_t needed = 0;
    CHECK(ag4_read_picture(o.h.file, ids[0], nullptr, nullptr, 0, &needed, nullptr) == AG4_LINK_REFUSED);
}

TEST_CASE("pictures: MaxPictureSize, unknown IDs, the arguments, a changed file") {
    ag4_config* config = nullptr;
    REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(config, AG4_OPT_MAX_PICTURE_SIZE, 1024, nullptr) == AG4_OK);   // the smallest allowed
    const Bytes jpg = image("exif.jpg");   // more than 9 KB
    REQUIRE(jpg.size() > 1024);
    Opened o(mb::cat({ib::tag_bytes(4, 0, ib::frame("APIC", apic("image/jpeg", 3, "", jpg))), mb::cbr(40, mb::FrameSpec{})}), config);
    ag4_config_free(config);
    const int64_t id = pictures(o.h.file).at(0);
    int32_t needed = 0;
    CHECK(ag4_read_picture(o.h.file, id, nullptr, nullptr, 0, &needed, nullptr) == AG4_LIMIT_EXCEEDED);
    CHECK(info_of(o.h.file, id).width == 40);   // its format and size come from the head, which the limit does not concern

    ag4_picture_info p{};
    p.struct_size = sizeof p;
    CHECK(ag4_get_picture_info(o.h.file, 1, &p, nullptr) == AG4_NOT_FOUND);   // the ID of the tag
    CHECK(ag4_get_picture_info(o.h.file, id + 1, &p, nullptr) == AG4_NOT_FOUND);
    p.struct_size = sizeof p - 1;
    CHECK(ag4_get_picture_info(o.h.file, id, &p, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_get_picture_string(o.h.file, id, 0, nullptr, 0, &needed, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_get_picture_string(o.h.file, id, 4, nullptr, 0, &needed, nullptr) == AG4_INVALID_ARGUMENT);
    int64_t ids[1] = {9};
    int32_t count = 0;
    CHECK(ag4_list_pictures(o.h.file, ids, 0, &count, nullptr) == AG4_BUFFER_TOO_SMALL);
    CHECK(count == 1);
    CHECK(ids[0] == 9);
    CHECK(ag4_list_pictures(o.h.file, ids, -1, &count, nullptr) == AG4_INVALID_ARGUMENT);

    Opened changed(mb::cat({ib::tag_bytes(4, 0, ib::frame("APIC", apic("image/png", 3, "", image("rgb.png")))), mb::cbr(40, mb::FrameSpec{})}));
    const int64_t cid = pictures(changed.h.file).at(0);
    changed.stream.data.push_back(std::byte{0});
    p.struct_size = sizeof p;
    CHECK(ag4_get_picture_info(changed.h.file, cid, &p, nullptr) == AG4_FILE_CHANGED);
}

TEST_CASE("pictures: the base64 pictures of a FLAC Vorbis comment (METADATA_BLOCK_PICTURE, COVERART) and a PICTURE block") {
    namespace fb = testsupport::flacb;
    const Bytes png = image("rgba.png");
    const Bytes jpg = image("exif.jpg");
    const Bytes gif = image("palette.gif");
    const std::string block = fb::base64(fb::picture(4, "image/png", "Hinten", 1, 2, 3, 0, png).payload);
    fb::StreamSpec spec;
    spec.total_samples = 4096;
    const Bytes flac = fb::stream_of(fb::audio(spec), {fb::vorbis_comment("v", {"TITLE=T", "METADATA_BLOCK_PICTURE=" + block, "COVERART=" + fb::base64(jpg),
                                                                                "COVERARTMIME=image/jpeg"}),
                                                       fb::picture(3, "image/gif", "Vorne", 0, 0, 0, 0, gif)});
    Opened o(flac, nullptr, "flac");
    const std::vector<int64_t> ids = pictures(o.h.file);
    REQUIRE(ids.size() == 3);
    const ag4_picture_info a = info_of(o.h.file, ids[0]);
    CHECK(a.type == AG4_PICTURE_BACK_COVER);
    CHECK(a.image_format == AG4_IMAGE_PNG);
    CHECK(a.width == 9);   // from the image, not from the block (1 x 2)
    CHECK(a.height == 11);
    CHECK(a.size == static_cast<int64_t>(png.size()));
    CHECK(a.linked == 0);
    CHECK(text_of(o.h.file, ids[0], AG4_PICTURE_TEXT_MIME) == "image/png");
    CHECK(text_of(o.h.file, ids[0], AG4_PICTURE_TEXT_DESCRIPTION) == "Hinten");
    CHECK(bytes_of(o.h.file, ids[0]) == png);
    const ag4_picture_info b = info_of(o.h.file, ids[1]);
    CHECK(b.type == AG4_PICTURE_OTHER);   // COVERART has no type: "Other" (Xiph wiki)
    CHECK(b.image_format == AG4_IMAGE_JPEG);
    CHECK(b.width == 40);
    CHECK(b.size == static_cast<int64_t>(jpg.size()));
    CHECK(text_of(o.h.file, ids[1], AG4_PICTURE_TEXT_MIME) == "image/jpeg");
    CHECK(bytes_of(o.h.file, ids[1]) == jpg);
    const ag4_picture_info c = info_of(o.h.file, ids[2]);
    CHECK(c.type == AG4_PICTURE_FRONT_COVER);
    CHECK(c.image_format == AG4_IMAGE_GIF);
    CHECK(bytes_of(o.h.file, ids[2]) == gif);
    CHECK(a.tag_id == b.tag_id);   // the Vorbis comment
    CHECK(c.tag_id != a.tag_id);   // the FlacPictures instance
    // the item of a base64 picture: kind picture, the base64 transform, its value the image
    for (const int64_t item_id : {a.item_id, b.item_id}) {
        ag4_item_info item{};
        item.struct_size = sizeof item;
        REQUIRE(ag4_get_item_info(o.h.file, item_id, &item, nullptr) == AG4_OK);
        CHECK(item.kind == AG4_ITEM_PICTURE);
        CHECK(item.transform == AG4_TRANSFORM_BASE64);
        CHECK(item.value_type == AG4_VALUE_BYTES);
        CHECK(item.value_size == (item_id == a.item_id ? static_cast<int64_t>(png.size()) : static_cast<int64_t>(jpg.size())));
        int32_t needed = 0, type = 0;
        REQUIRE(ag4_read_item_value(o.h.file, item_id, nullptr, nullptr, 0, &needed, &type, nullptr) == AG4_OK);
        CHECK(needed == item.value_size);
        CHECK(type == AG4_VALUE_BYTES);
    }
}

TEST_CASE("pictures: MaxPictureSize holds for a base64 picture") {
    namespace fb = testsupport::flacb;
    ag4_config* config = nullptr;
    REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(config, AG4_OPT_MAX_PICTURE_SIZE, 1024, nullptr) == AG4_OK);
    const Bytes jpg = image("exif.jpg");
    fb::StreamSpec spec;
    spec.total_samples = 4096;
    Opened o(fb::stream_of(fb::audio(spec), {fb::vorbis_comment("v", {"COVERART=" + fb::base64(jpg)})}), config, "flac");
    ag4_config_free(config);
    const int64_t id = pictures(o.h.file).at(0);
    int32_t needed = 0;
    CHECK(ag4_read_picture(o.h.file, id, nullptr, nullptr, 0, &needed, nullptr) == AG4_LIMIT_EXCEEDED);
}
