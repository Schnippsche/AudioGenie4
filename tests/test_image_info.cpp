// SPDX-License-Identifier: LGPL-2.1-or-later
// The format and the size of images from their head.  The images and their values come from Pillow (tools/check/gen_image_cases.py, the
// table tests/data/images/cases.inc); the HEIF header and the damaged heads are built by hand from the specifications.
#include "catch2/catch_amalgamated.hpp"

#include "images/image_info.hpp"

#include <ag4/ag4.h>

#include <fstream>
#include <string>
#include <vector>

using namespace ag4;
using Bytes = std::vector<std::byte>;

namespace {

struct Case {
    const char* name;
    int format;
    uint32_t width, height, depth;
};
const Case kCases[] = {
#include "data/images/cases.inc"
};

Bytes image(const std::string& name) {
    std::ifstream in(std::string(AG4_TEST_DATA_DIR) + "/images/" + name, std::ios::binary);
    REQUIRE(in);
    const std::vector<char> c((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Bytes b;
    for (char x : c) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(x)));
    return b;
}

Bytes b(std::initializer_list<int> v) {
    Bytes r;
    for (int x : v) r.push_back(static_cast<std::byte>(x));
    return r;
}

void put(Bytes& to, const Bytes& from) { to.insert(to.end(), from.begin(), from.end()); }
Bytes text(const std::string& s) {
    Bytes r;
    for (char c : s) r.push_back(static_cast<std::byte>(c));
    return r;
}
Bytes be32(uint32_t v) { return b({int(v >> 24), int((v >> 16) & 0xFF), int((v >> 8) & 0xFF), int(v & 0xFF)}); }
Bytes box(const std::string& type, const Bytes& body) {
    Bytes r = be32(static_cast<uint32_t>(8 + body.size()));
    put(r, text(type));
    put(r, body);
    return r;
}

// image_info on the first n bytes, growing n as far as `needed` asks (as the picture API does).
ImageInfo detect(const Bytes& all, size_t first = 4096) {
    size_t n = std::min(first, all.size());
    ImageInfo info = image_info(std::span(all).first(n));
    while (info.needed > n && info.needed <= all.size()) {
        n = static_cast<size_t>(info.needed);
        info = image_info(std::span(all).first(n));
    }
    return info;
}

}  // namespace

TEST_CASE("image_info: the images of Pillow") {
    REQUIRE(std::size(kCases) == 22);
    for (const Case& c : kCases) {
        INFO(c.name);
        const ImageInfo info = detect(image(c.name));
        CHECK(static_cast<int>(info.format) == c.format);
        CHECK(info.width == c.width);
        CHECK(info.height == c.height);
        CHECK(info.depth == c.depth);
    }
}

TEST_CASE("image_info: a JPEG whose frame header lies behind 9 KB of EXIF needs a second, larger head") {
    const Bytes jpg = image("exif.jpg");
    const ImageInfo head = image_info(std::span(jpg).first(4096));
    CHECK(head.format == ImageFormat::Jpeg);
    CHECK(head.width == 0);
    CHECK(head.needed > 4096);
    CHECK(head.needed <= jpg.size());
    // the picture API reads `needed` and 4 KiB more, so that one more read is enough for the usual image
    const ImageInfo more = image_info(std::span(jpg).first(std::min<size_t>(jpg.size(), static_cast<size_t>(head.needed) + 4096)));
    CHECK(more.width == 40);
    CHECK(more.needed == 0);
}

TEST_CASE("image_info: HEIF from its boxes (ISO/IEC 23008-12)") {
    Bytes ftyp_body = text("heic");
    put(ftyp_body, b({0, 0, 0, 0}));
    put(ftyp_body, text("mif1heic"));
    Bytes ispe = b({0, 0, 0, 0});
    put(ispe, be32(4032));
    put(ispe, be32(3024));
    const Bytes pixi = b({0, 0, 0, 0, 3, 10, 10, 10});
    Bytes properties = box("ispe", ispe);
    put(properties, box("pixi", pixi));
    const Bytes ipco = box("ipco", properties);
    Bytes meta_body = b({0, 0, 0, 0});
    put(meta_body, box("hdlr", b({0, 0, 0, 0, 0, 0, 0, 0, 'p', 'i', 'c', 't', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0})));
    put(meta_body, box("iprp", ipco));
    Bytes file = box("ftyp", ftyp_body);
    put(file, box("meta", meta_body));
    const ImageInfo info = image_info(file);
    CHECK(info.format == ImageFormat::Heif);
    CHECK(info.width == 4032);
    CHECK(info.height == 3024);
    CHECK(info.depth == 30);
    // AVIF among the compatible brands wins
    Bytes avif = file;
    for (size_t i = 16; i < 20; ++i) avif[i] = text("avif")[i - 16];
    CHECK(image_info(avif).format == ImageFormat::Avif);
}

TEST_CASE("image_info: heads that Pillow does not write, built from the specifications") {
    // BMP with BITMAPINFOHEADER and a negative height: the rows go from the top down, the height is 7
    Bytes bmp = text("BM");
    put(bmp, Bytes(12, std::byte{0}));
    put(bmp, b({40, 0, 0, 0, 5, 0, 0, 0, 0xF9, 0xFF, 0xFF, 0xFF, 1, 0, 24, 0}));
    const ImageInfo top_down = image_info(bmp);
    CHECK(top_down.format == ImageFormat::Bmp);
    CHECK(top_down.width == 5);
    CHECK(top_down.height == 7);
    CHECK(top_down.depth == 24);
    // TIFF big-endian with SHORT entries: ImageWidth 300, ImageLength 20, BitsPerSample 8 (one sample)
    Bytes tif = b({'M', 'M', 0, 42, 0, 0, 0, 8, 0, 3});
    put(tif, b({0x01, 0x00, 0, 3, 0, 0, 0, 1, 0x01, 0x2C, 0, 0}));
    put(tif, b({0x01, 0x01, 0, 3, 0, 0, 0, 1, 0x00, 0x14, 0, 0}));
    put(tif, b({0x01, 0x02, 0, 3, 0, 0, 0, 1, 0x00, 0x08, 0, 0}));
    const ImageInfo be = image_info(tif);
    CHECK(be.format == ImageFormat::Tiff);
    CHECK(be.width == 300);
    CHECK(be.height == 20);
    CHECK(be.depth == 8);
    // WebP lossy (RFC 9649, VP8 key frame header) with the two scale bits of width and height set
    Bytes webp = text("RIFF");
    put(webp, b({22, 0, 0, 0}));
    put(webp, text("WEBPVP8 "));
    put(webp, b({10, 0, 0, 0, 0x10, 0x02, 0x00, 0x9D, 0x01, 0x2A, 45, 0xC0, 29, 0x40}));
    const ImageInfo scaled = image_info(webp);
    CHECK(scaled.width == 45);
    CHECK(scaled.height == 29);
}

TEST_CASE("image_info: other and damaged heads never read past their bytes") {
    CHECK(image_info({}).format == ImageFormat::Unknown);
    CHECK(image_info(text("not an image")).format == ImageFormat::Unknown);
    // every prefix of every image: the format may be known, a size never wrong, no read outside (ASan, MSVC checked iterators)
    for (const Case& c : kCases) {
        INFO(c.name);
        const Bytes all = image(c.name);
        for (size_t n = 0; n < std::min<size_t>(all.size(), 600); ++n) {
            const ImageInfo info = image_info(std::span(all).first(n));
            if (info.width != 0) CHECK(info.width == c.width);
        }
    }
    // a JPEG whose segment length is shorter than its own two bytes, a PNG without IHDR, a BMP with an unknown header
    CHECK(image_info(b({0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x01})).width == 0);
    Bytes png = image("rgb.png");
    png[12] = std::byte{'X'};
    CHECK(image_info(png).format == ImageFormat::Png);
    CHECK(image_info(png).width == 0);
    Bytes bmp = image("rgb.bmp");
    bmp[14] = std::byte{20};
    CHECK(image_info(bmp).width == 0);
    // a TIFF whose IFD offset points far behind the head asks for more, not for a read
    Bytes tif = b({'M', 'M', 0, 42, 0x7F, 0, 0, 0});
    CHECK(image_info(tif).needed == 0x7F000000ull + 2);
}

// The media types and extensions of the formats a picture can be written in: the IANA media type registry (fetched 2026-11-13, tools/check/picture_media.py).
TEST_CASE("image_mime and image_extension: the eight formats, nothing for Unknown and Link", "[image-info][picture]") {
    struct Row {
        ImageFormat format;
        const char* mime;
        const char* extension;
    };
    const Row rows[] = {{ImageFormat::Jpeg, "image/jpeg", "jpg"}, {ImageFormat::Png, "image/png", "png"},   {ImageFormat::Gif, "image/gif", "gif"},
                        {ImageFormat::Bmp, "image/bmp", "bmp"},   {ImageFormat::Tiff, "image/tiff", "tif"}, {ImageFormat::WebP, "image/webp", "webp"},
                        {ImageFormat::Avif, "image/avif", "avif"}, {ImageFormat::Heif, "image/heif", "heif"}};
    for (const Row& r : rows) {
        CHECK(image_mime(r.format) == r.mime);
        CHECK(image_extension(r.format) == r.extension);
    }
    // the HEVC brands (owner, 2026-11-13)
    CHECK(image_mime(ImageFormat::Heif, true) == "image/heic");
    CHECK(image_extension(ImageFormat::Heif, true) == "heic");
    CHECK(image_mime(ImageFormat::Png, true) == "image/png");
    CHECK(image_mime(ImageFormat::Unknown).empty());
    CHECK(image_mime(ImageFormat::Link).empty());
    CHECK(image_extension(ImageFormat::Unknown).empty());
    CHECK(image_extension(ImageFormat::Link).empty());
    // the cases of the library's own test images: the table agrees with the format of each file (the extension of the file name is the extension of the table)
    for (const Case& c : kCases) {
        const std::string name = c.name;
        const ImageFormat f = static_cast<ImageFormat>(c.format);
        const std::string ext = name.substr(name.rfind('.') + 1);
        CHECK(std::string(image_extension(f)) == ext);
    }
}

TEST_CASE("image_info: the brand decides between image/heic and image/heif", "[image-info][picture]") {
    const auto file_with = [](const std::string& major, const std::string& compatible) {
        Bytes body = text(major);
        put(body, b({0, 0, 0, 0}));
        put(body, text(compatible));
        return box("ftyp", body);
    };
    for (const char* brand : {"heic", "heix", "heim", "heis"}) {
        const ImageInfo info = image_info(file_with(brand, brand));
        CHECK(info.format == ImageFormat::Heif);
        CHECK(info.hevc);
        CHECK(image_mime(info.format, info.hevc) == "image/heic");
    }
    const ImageInfo plain = image_info(file_with("mif1", "mif1"));
    CHECK(plain.format == ImageFormat::Heif);
    CHECK_FALSE(plain.hevc);
    CHECK(image_mime(plain.format, plain.hevc) == "image/heif");
    CHECK(image_info(file_with("mif1", "heic")).hevc);   // a compatible brand of the HEVC family
    CHECK_FALSE(image_info(file_with("avif", "mif1")).hevc);
}
