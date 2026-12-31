// SPDX-License-Identifier: LGPL-2.1-or-later
// The PICTURE metadata block of a native FLAC stream against RFC 9639 8.8 (Table 12: the fields; Table 13: the picture types).  The inputs come
// from the builder (tests/support/flac_builder.hpp, itself checked against ffprobe and libFLAC) or are written byte for byte from the RFC;
// expected values come from the RFC and from the parameters given to the builder.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "support/flac_builder.hpp"
#include "tags/flac_picture.hpp"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace fb = testsupport::flacb;
using namespace ag4;

namespace {

constexpr uint64_t kAt = 5000;   // where the block payload pretends to start in the file

fb::Bytes from_hex(const std::string& text) {
    fb::Bytes out;
    int pending = -1;
    for (char c : text) {
        int v;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        else continue;
        if (pending < 0) {
            pending = v;
        } else {
            out.push_back(static_cast<std::byte>(pending * 16 + v));
            pending = -1;
        }
    }
    return out;
}

const fb::Bytes kData = {std::byte{0xDE}, std::byte{0xAD}, std::byte{0xBE}, std::byte{0xEF}};

FlacPictureRead read(const fb::Bytes& payload) {
    ag4::Budget budget(Limits::defaults());
    return read_flac_picture(payload, kAt, Limits::defaults(), budget);
}

fb::Bytes built(uint32_t type, const std::string& mime, const std::string& description, const fb::Bytes& data = kData) {
    return fb::picture(type, mime, description, 16, 32, 24, 0, data).payload;
}

void check_failure(const fb::Bytes& payload) {
    try {
        (void)read(payload);
        FAIL("no failure");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_INVALID_STRUCTURE);
    }
}

bool has_warning(const FlacPictureRead& r, const std::string& part) {
    return std::any_of(r.diagnostics.begin(), r.diagnostics.end(),
                       [&](const Diagnostic& d) { return d.severity == Severity::Warning && d.text.find(part) != std::string::npos; });
}

}  // namespace

TEST_CASE("FLAC picture: the fields of the RFC byte for byte", "[flac-picture]") {
    // type 3, "image/png", "Front", 16 x 32, 24 bits, 0 colours, 4 data bytes: every length big endian (RFC 9639 8.8, Table 12)
    const fb::Bytes payload = from_hex(
        "00000003" "00000009" "696d6167652f706e67" "00000005" "46726f6e74" "00000010" "00000020" "00000018" "00000000" "00000004" "deadbeef");
    REQUIRE(payload.size() == 4 + 4 + 9 + 4 + 5 + 16 + 4 + 4);
    CHECK(payload == built(3, "image/png", "Front"));
    const FlacPictureRead r = read(payload);
    CHECK(r.item.key == "PICTURE");
    CHECK(r.item.kind == ItemKind::Picture);
    CHECK(r.item.raw.offset == kAt);
    CHECK(r.item.raw.length == payload.size());
    CHECK(r.item.mime == "image/png");
    CHECK(r.item.description == "Front");
    CHECK(r.item.numbers == std::vector<uint64_t>{3, 16, 32, 24, 0});
    REQUIRE(r.item.payload.has_value());
    CHECK(r.item.payload->offset == kAt + payload.size() - 4);
    CHECK(r.item.payload->length == 4);
    CHECK(r.item.value_size == 4);
    CHECK(r.item.transform == kTransformNone);
    CHECK(r.item.encoding == Encoding::Utf8);
    CHECK(r.info.type == PictureType::FrontCover);
    CHECK(r.info.mime == "image/png");
    CHECK(r.info.description == "Front");
    CHECK(r.info.data.offset == kAt + payload.size() - 4);
    CHECK(r.info.data.length == 4);
    CHECK(r.info.size == 4);
    CHECK(r.info.transform == kTransformNone);
    CHECK_FALSE(r.info.linked);
    CHECK(r.diagnostics.empty());
}

TEST_CASE("FLAC picture: the numbers are the fields as stored, not what the image holds", "[flac-picture]") {
    const FlacPictureRead r = read(fb::picture(4, "image/jpeg", "", 0x01020304, 0xFFFFFFFFu, 0x80000000u, 256, kData).payload);
    CHECK(r.item.numbers == std::vector<uint64_t>{4, 0x01020304, 0xFFFFFFFFull, 0x80000000ull, 256});
}

TEST_CASE("FLAC picture: all 21 types of Table 13", "[flac-picture]") {
    const PictureType expected[21] = {PictureType::Other,       PictureType::FileIcon32,    PictureType::OtherFileIcon,   PictureType::FrontCover,
                                      PictureType::BackCover,   PictureType::Leaflet,       PictureType::Media,           PictureType::LeadArtist,
                                      PictureType::Artist,      PictureType::Conductor,     PictureType::Band,            PictureType::Composer,
                                      PictureType::Lyricist,    PictureType::RecordingLocation, PictureType::DuringRecording, PictureType::DuringPerformance,
                                      PictureType::ScreenCapture, PictureType::BrightFish,  PictureType::Illustration,    PictureType::BandLogo,
                                      PictureType::PublisherLogo};
    for (uint32_t t = 0; t <= 20; ++t) {
        const FlacPictureRead r = read(built(t, "image/png", "d"));
        INFO("type " << t);
        CHECK(r.info.type == expected[t]);
        CHECK(static_cast<uint32_t>(r.info.type) == t);
        CHECK(r.item.numbers.at(0) == t);
        CHECK(r.diagnostics.empty());
    }
}

TEST_CASE("FLAC picture: reserved types above 20 are read as Other with a warning", "[flac-picture]") {
    for (const uint32_t t : {21u, 22u, 255u, 0x80000000u, 0xFFFFFFFFu}) {
        const FlacPictureRead r = read(built(t, "image/png", "d"));
        INFO("type " << t);
        CHECK(r.info.type == PictureType::Other);
        CHECK(r.item.numbers.at(0) == t);   // the native value stays
        CHECK(has_warning(r, "reserved"));
    }
}

TEST_CASE("FLAC picture: the media type --> makes a linked picture", "[flac-picture]") {
    const std::string uri = "https://example.org/cover.jpg";
    fb::Bytes data;
    for (const char c : uri) data.push_back(static_cast<std::byte>(c));
    const FlacPictureRead r = read(built(3, "-->", "linked", data));
    CHECK(r.info.linked);
    CHECK(r.info.mime == "-->");
    CHECK(r.info.data.length == 0);
    CHECK(r.info.size == 0);
    CHECK(r.item.texts == std::vector<std::string>{uri});
    REQUIRE(r.item.payload.has_value());
    CHECK(r.item.payload->length == uri.size());
    CHECK(r.diagnostics.empty());
    // only the exact string counts
    CHECK_FALSE(read(built(3, "--", "x")).info.linked);
    CHECK_FALSE(read(built(3, "-->x", "x")).info.linked);
    CHECK_FALSE(read(built(3, "image/png", "-->")).info.linked);
}

TEST_CASE("FLAC picture: a length past the end of the block is refused at each of the three lengths", "[flac-picture]") {
    const fb::Bytes good = built(3, "image/png", "Front");
    // the media type length
    fb::Bytes a = good;
    a[4] = std::byte{0xFF};
    check_failure(a);
    // the description length
    fb::Bytes b = good;
    b[4 + 4 + 9 + 3] = std::byte{0xFF};
    check_failure(b);
    // the data length
    fb::Bytes c = good;
    c[good.size() - 4 - 1] = std::byte{9};
    check_failure(c);
    // a length of 4 GiB - 1 does not overflow in any of them
    for (const size_t at : {size_t{4}, size_t{4 + 4 + 9}, size_t{4 + 4 + 9 + 4 + 5 + 16}}) {
        fb::Bytes d = good;
        for (size_t k = 0; k < 4; ++k) d[at + k] = std::byte{0xFF};
        check_failure(d);
    }
    // the block cut at every position inside the header fields and the data
    for (size_t n = 0; n < good.size(); ++n) {
        fb::Bytes cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(n));
        check_failure(cut);
    }
    CHECK_NOTHROW(read(good));
}

TEST_CASE("FLAC picture: bytes behind the data belong to the block and are not read", "[flac-picture]") {
    fb::Bytes p = built(3, "image/png", "Front");
    p.push_back(std::byte{0});
    const FlacPictureRead r = read(p);
    CHECK(r.info.data.length == 4);
    CHECK(r.item.raw.length == p.size());
}

TEST_CASE("FLAC picture: a media type with a control byte is kept with a warning", "[flac-picture]") {
    const FlacPictureRead r = read(built(3, "image/p\x01ng", "d"));
    CHECK(r.info.mime == "image/p\x01ng");
    CHECK(r.item.mime == "image/p\x01ng");
    CHECK(has_warning(r, "printable ASCII"));
    CHECK(r.info.data.length == 4);
    const FlacPictureRead s = read(built(3, "image/p\x7F" "ng", "d"));
    CHECK(has_warning(s, "printable ASCII"));
    const FlacPictureRead t = read(built(3, "image/\xC3\xA9", "d"));   // a byte above 0x7E
    CHECK(has_warning(t, "printable ASCII"));
    CHECK(t.info.mime == "image/\xC3\x83\xC2\xA9");   // read as ISO 8859-1, so that the string stays valid UTF-8
    // a blank (0x20) and the tilde (0x7E) are inside the range
    CHECK(read(built(3, "a b~", "d")).diagnostics.empty());
}

TEST_CASE("FLAC picture: an empty media type and an empty description", "[flac-picture]") {
    const FlacPictureRead r = read(built(0, "", ""));
    CHECK(r.info.mime.empty());
    CHECK(r.info.description.empty());
    CHECK(r.info.data.length == 4);
    CHECK_FALSE(r.info.linked);
    CHECK(r.diagnostics.empty());
}

TEST_CASE("FLAC picture: the description is UTF-8; invalid bytes become U+FFFD with a warning", "[flac-picture]") {
    const FlacPictureRead r = read(built(3, "image/png", "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D"));
    CHECK(r.info.description == "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D");
    CHECK(r.item.description == r.info.description);
    CHECK(r.diagnostics.empty());
    const FlacPictureRead s = read(built(3, "image/png", "Caf\xE9"));
    CHECK(s.info.description == "Caf\xEF\xBF\xBD");
    CHECK(has_warning(s, "description"));
}

TEST_CASE("FLAC picture: zero-length data", "[flac-picture]") {
    const fb::Bytes p = built(3, "image/png", "Front", {});
    const FlacPictureRead r = read(p);
    CHECK(r.info.data.length == 0);
    CHECK(r.info.data.offset == kAt + p.size());
    CHECK(r.info.size == 0);
    REQUIRE(r.item.payload.has_value());
    CHECK(r.item.payload->length == 0);
    CHECK_FALSE(r.info.linked);
    // a linked picture without a URI
    const FlacPictureRead l = read(built(3, "-->", "", {}));
    CHECK(l.info.linked);
    CHECK(l.item.texts == std::vector<std::string>{""});
}

TEST_CASE("FLAC picture: the data range lies inside the raw range of the item", "[flac-picture]") {
    for (const size_t n : {size_t{0}, size_t{1}, size_t{1000}}) {
        const FlacPictureRead r = read(built(3, "image/jpeg", "x", fb::Bytes(n, std::byte{7})));
        REQUIRE(r.item.payload.has_value());
        CHECK(r.item.payload->offset >= r.item.raw.offset);
        CHECK(r.item.payload->offset + r.item.payload->length == r.item.raw.offset + r.item.raw.length);
        CHECK(r.item.payload->length == n);
        CHECK(r.info.data.length == n);
    }
}

// ---- writing a picture (step 5, P11): build_flac_picture against the vectors of tools/check/flac_reference.py (RFC 9639 8.8, checked there against metaflac,
// flac -t, mutagen and ffprobe): `py -3.11 -I tools\check\flac_reference.py --vectors-pictures`, the picture_* lines

namespace {

const std::map<std::string, std::string> kPictureVectors = {
    {"picture_A",
     "0000000300000009696d6167652f706e6700000000000000000000000000000000000000000000000889504e470d0a1a0a"},
    {"picture_B",
     "000000040000000a696d6167652f6a706567000000046261636b0000000000000000000000000000000000000004ffd8ffe0"},
    {"picture_C",
     "0000000000000009696d6167652f706e670000000478e282ac000000000000000000000000000000000000001089504e470d0a1a0a0000000000000000"},
    {"picture_N1",
     "000000050000000a696d6167652f6a706567000000016e0000000000000000000000000000000000000008ffd8ffe000000000"},
    {"picture_N2",
     "0000000600000009696d6167652f706e67000000016d000000000000000000000000000000000000000b89504e470d0a1a0a000000"},
};

fb::Bytes bytes_of_hex(const std::string& s) { return from_hex(s); }

PictureSpec spec(PictureType type, const std::string& mime, ImageFormat format, uint32_t width = 0, uint32_t height = 0, uint32_t depth = 0) {
    PictureSpec s;
    s.type = type;
    s.mime = mime;
    s.format = format;
    s.width = width;
    s.height = height;
    s.depth = depth;
    return s;
}

}  // namespace

TEST_CASE("build_flac_picture: the five picture payloads of the reference", "[flac-picture]") {
    const fb::Bytes png8 = bytes_of_hex("89504e470d0a1a0a");
    const fb::Bytes jpg4 = bytes_of_hex("ffd8ffe0");
    // A: type 3, image/png, no description, the signature; B: type 4, image/jpeg, "back"; C: type 0, "x" and the euro sign (3 bytes in UTF-8) and 8 zero bytes behind the
    // signature; N1: type 5, image/jpeg, "n", the JPEG start and 4 zero bytes; N2: type 6, image/png, "m", the signature and 3 zero bytes (no size: 0 x 0)
    CHECK(build_flac_picture(spec(PictureType::FrontCover, "image/png", ImageFormat::Png), "", png8) == bytes_of_hex(kPictureVectors.at("picture_A")));
    CHECK(build_flac_picture(spec(PictureType::BackCover, "image/jpeg", ImageFormat::Jpeg), "back", jpg4) == bytes_of_hex(kPictureVectors.at("picture_B")));
    fb::Bytes c_data = png8;
    c_data.resize(16);
    CHECK(build_flac_picture(spec(PictureType::Other, "image/png", ImageFormat::Png), "x\xE2\x82\xAC", c_data) == bytes_of_hex(kPictureVectors.at("picture_C")));
    fb::Bytes n1_data = jpg4;
    n1_data.resize(8);
    CHECK(build_flac_picture(spec(PictureType::Leaflet, "image/jpeg", ImageFormat::Jpeg), "n", n1_data) == bytes_of_hex(kPictureVectors.at("picture_N1")));
    fb::Bytes n2_data = png8;
    n2_data.resize(11);
    CHECK(build_flac_picture(spec(PictureType::Media, "image/png", ImageFormat::Png), "m", n2_data) == bytes_of_hex(kPictureVectors.at("picture_N2")));
}

TEST_CASE("build_flac_picture: width, height and depth are written, the colour count is 0 (the fields of RFC 9639 8.8 byte for byte)", "[flac-picture]") {
    // type 3, "image/png", "Front", 16 x 32, 24 bits, 0 colours, 4 data bytes: the same bytes as the test of the fields above
    const fb::Bytes want = from_hex("00000003" "00000009" "696d6167652f706e67" "00000005" "46726f6e74" "00000010" "00000020" "00000018" "00000000" "00000004" "deadbeef");
    const fb::Bytes got = build_flac_picture(spec(PictureType::FrontCover, "image/png", ImageFormat::Png, 16, 32, 24), "Front", kData);
    CHECK(got == want);
    // the builder of the tests (checked against ffprobe and libFLAC) writes the same
    CHECK(got == built(3, "image/png", "Front"));
    // and the reader reads it back (a second check, not the yardstick)
    const FlacPictureRead r = read(got);
    CHECK(r.item.numbers == std::vector<uint64_t>{3, 16, 32, 24, 0});
    CHECK(r.info.type == PictureType::FrontCover);
    CHECK(r.info.mime == "image/png");
    CHECK(r.info.description == "Front");
    CHECK(r.info.size == 4);
    CHECK(r.diagnostics.empty());
    // every type 0 to 20 reads back as itself
    for (uint32_t t = 0; t <= 20; ++t) CHECK(static_cast<uint32_t>(read(build_flac_picture(spec(static_cast<PictureType>(t), "image/jpeg", ImageFormat::Jpeg, 1, 1, 8), "d", kData)).info.type) == t);
}

TEST_CASE("build_flac_picture: a payload above 0xFFFFFF is too large, one of exactly 0xFFFFFF is not", "[flac-picture]") {
    // the fixed part: 4 + 4 + len("image/png") + 4 + len(description) + 20
    const size_t fixed = 4 + 4 + 9 + 4 + 5 + 20;
    const PictureSpec s = spec(PictureType::FrontCover, "image/png", ImageFormat::Png, 1, 1, 8);
    const fb::Bytes exact(0xFFFFFF - fixed, std::byte{7});
    const fb::Bytes blob = build_flac_picture(s, "Front", exact);
    CHECK(blob.size() == 0xFFFFFF);
    const fb::Bytes over(0xFFFFFF - fixed + 1, std::byte{7});
    try {
        (void)build_flac_picture(s, "Front", over);
        FAIL("a payload above 0xFFFFFF is refused");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_VALUE_TOO_LARGE);
    }
    // the description counts too
    try {
        (void)build_flac_picture(s, "Frontx", exact);
        FAIL("a description that tips the payload over the limit is refused");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_VALUE_TOO_LARGE);
    }
}

TEST_CASE("build_flac_picture: a type above 20 is an internal error", "[flac-picture]") {
    try {
        (void)build_flac_picture(spec(static_cast<PictureType>(21), "image/png", ImageFormat::Png), "", kData);
        FAIL("type 21");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_INTERNAL);
    }
}

TEST_CASE("build_flac_picture: a block without an image is an internal error (P18); any format is written", "[flac-picture]") {
    const auto status = [](const PictureSpec& s, std::span<const std::byte> data) -> ag4_status {
        try {
            (void)build_flac_picture(s, "", data);
            return AG4_OK;
        } catch (const Failure& f) {
            return f.status();
        }
    };
    CHECK(status(spec(PictureType::FrontCover, "image/png", ImageFormat::Png), kData) == AG4_OK);
    CHECK(status(spec(PictureType::FrontCover, "image/png", ImageFormat::Png), {}) == AG4_INTERNAL);
    CHECK(status(spec(PictureType::FrontCover, "image/png", ImageFormat::Unknown), kData) == AG4_OK);
    CHECK(status(spec(PictureType::FrontCover, "-->", ImageFormat::Unknown), kData) == AG4_OK);
}
