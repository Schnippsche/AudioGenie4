// SPDX-License-Identifier: LGPL-2.1-or-later
// Writing per tag, step 5: the picture calls ag4_add_picture and ag4_remove_picture (plan 2026-11-13-tag-level-pictures.md, Task 3: P1 to P21).  Through the C
// API on built files, with the images of tests/data/images (their format and size from cases.inc, written by Pillow, never from image_info), read back by a
// second ag4_open.  The expected values are the rules of the plan, not the output.  The FLAC cases of Task 3 test what the call decides; the FLAC saves with a
// picture change came with the planner of Task 4b (the tests at the end of this file).
#include "catch2/catch_amalgamated.hpp"

#include "session/file.hpp"
#include "support/aiff_write_checks.hpp"
#include "support/flac_builder.hpp"
#include "support/flac_write_checks.hpp"
#include "support/id3v2_builder.hpp"
#include "support/picture_checks.hpp"
#include "support/riff_builder.hpp"
#include "support/tempdir.hpp"
#include "support/wav_write_checks.hpp"
#include "support/write_checks.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using Bytes = std::vector<std::byte>;
namespace wc = writecheck;
namespace ib = id3v2_builder;
namespace rb = testsupport::riffb;
namespace fbl = testsupport::flacb;

struct Handle {
    ag4_file* file = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { ag4_close(file); }
};

struct Disk {
    testsupport::TempDir dir;
    std::filesystem::path local;
    std::string path;
    explicit Disk(const Bytes& bytes, const char* name = "song.mp3") : local(dir.path() / name), path(testsupport::utf8(local)) { testsupport::write_file(local, bytes); }
    Bytes contents() const { return testsupport::read_file(local); }
};

ag4_status open(Handle& h, const std::string& path, const ag4_call_options* options = nullptr) { return ag4_open(path.c_str(), options, &h.file, nullptr); }

// A configuration with one integer option, for ag4_open or a save.
struct Options {
    ag4_config* config = nullptr;
    ag4_call_options call{};
    Options(std::initializer_list<std::pair<int32_t, int64_t>> values) {
        REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
        for (const auto& [option, value] : values) REQUIRE(ag4_config_set_int(config, option, value, nullptr) == AG4_OK);
        call.struct_size = sizeof call;
        call.config = config;
    }
    ~Options() { ag4_config_free(config); }
    Options(const Options&) = delete;
    Options& operator=(const Options&) = delete;
};

// ---- the images (tests/support/picture_checks.hpp: cases.inc, the bytes, the media types and extensions of P6)

using pictest::ImageCase;
using pictest::extension_of;
using pictest::image;
using pictest::image_case;
using pictest::mime_of;

// A PNG of `total` bytes: the head of rgb.png (signature and IHDR: 70 x 3 pixels), then filler.  image_info reads only the head.
Bytes big_png(size_t total) {
    Bytes b = image("rgb.png");
    b.resize(total, std::byte{0x42});
    return b;
}

// A HEIF head by hand (ISO/IEC 23008-12): an ftyp box with the major brand and mif1 compatible; no size.
Bytes heif_head(const char* brand) {
    Bytes b;
    const auto text = [&](const char* s) {
        for (; *s; ++s) b.push_back(static_cast<std::byte>(*s));
    };
    for (const int v : {0, 0, 0, 24}) b.push_back(static_cast<std::byte>(v));
    text("ftyp");
    text(brand);
    for (int i = 0; i < 4; ++i) b.push_back(std::byte{0});
    text("mif1");
    text(brand);
    return b;
}

// A JPEG whose head holds no frame header: the format is known, the size is not (0 x 0).
Bytes jpeg_without_size() {
    Bytes b;
    for (const int v : {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 0x4A, 0x46, 0x49, 0x46, 0, 1, 1, 0, 0, 1, 0, 1, 0, 0, 0xFF, 0xD9}) b.push_back(static_cast<std::byte>(v));
    return b;
}

// ---- the calls

std::string message_of(ag4_error* e) {
    if (!e) return {};
    int32_t needed = 0;
    std::string out;
    if (ag4_error_message(e, nullptr, 0, &needed) == AG4_BUFFER_TOO_SMALL || needed > 0) {
        out.assign(static_cast<size_t>(needed), '\0');
        REQUIRE(ag4_error_message(e, out.data(), needed, &needed) == AG4_OK);
        while (!out.empty() && out.back() == '\0') out.pop_back();
    }
    ag4_error_free(e);
    return out;
}

ag4_status add(Handle& h, int64_t tag, int32_t type, const char* description, const Bytes& data, int64_t* id = nullptr, std::string* message = nullptr) {
    ag4_error* e = nullptr;
    const ag4_status st = ag4_add_picture(h.file, tag, type, description, reinterpret_cast<const uint8_t*>(data.data()), static_cast<int32_t>(data.size()), id, &e);
    const std::string m = message_of(e);
    if (message) *message = m;
    return st;
}

ag4_status remove_picture(Handle& h, int64_t id, std::string* message = nullptr) {
    ag4_error* e = nullptr;
    const ag4_status st = ag4_remove_picture(h.file, id, &e);
    const std::string m = message_of(e);
    if (message) *message = m;
    return st;
}

bool saved(ag4_status st) { return st == AG4_OK || st == AG4_OK_WITH_WARNINGS; }

ag4_status save(Handle& h, ag4_save_report* report = nullptr, const ag4_call_options* options = nullptr, std::string* message = nullptr) {
    ag4_error* e = nullptr;
    const ag4_status st = ag4_save_changes(h.file, options, report, &e);
    const std::string m = message_of(e);
    if (message) *message = m;
    return st;
}

std::string save_messages(const Handle& h) {
    int32_t needed = 0;
    ag4_get_save_messages(h.file, nullptr, 0, &needed, nullptr);
    std::string out(static_cast<size_t>(needed), '\0');
    if (needed > 0) REQUIRE(ag4_get_save_messages(h.file, out.data(), needed, &needed, nullptr) == AG4_OK);
    while (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

ag4_save_report fresh_report() {
    ag4_save_report r{};
    r.struct_size = sizeof r;
    r.strategy = -1;
    return r;
}

std::vector<int64_t> tags_of_type(const Handle& h, int32_t type) {
    int32_t n = 0;
    REQUIRE(ag4_list_tags(h.file, nullptr, 0, &n, nullptr) == AG4_OK);
    std::vector<int64_t> ids(static_cast<size_t>(n));
    REQUIRE(ag4_list_tags(h.file, ids.data(), n, &n, nullptr) == AG4_OK);
    std::vector<int64_t> out;
    for (const int64_t id : ids) {
        ag4_tag_info info{};
        info.struct_size = sizeof info;
        REQUIRE(ag4_get_tag_info(h.file, id, &info, nullptr) == AG4_OK);
        if (info.type == type) out.push_back(id);
    }
    return out;
}

int64_t tag_of_type(const Handle& h, int32_t type) {
    const std::vector<int64_t> ids = tags_of_type(h, type);
    return ids.empty() ? 0 : ids.front();
}

int64_t new_tag(Handle& h, int32_t type) {
    int64_t id = 0;
    REQUIRE(ag4_add_tag(h.file, type, &id, nullptr) == AG4_OK);
    return id;
}

std::vector<int64_t> item_ids(const Handle& h, int64_t tag) {
    int32_t n = 0;
    REQUIRE(ag4_list_items(h.file, tag, nullptr, 0, &n, nullptr) == AG4_OK);
    std::vector<int64_t> ids(static_cast<size_t>(n));
    REQUIRE(ag4_list_items(h.file, tag, ids.data(), n, &n, nullptr) == AG4_OK);
    return ids;
}

std::string item_key(const Handle& h, int64_t item) {
    int32_t needed = 0;
    ag4_get_item_string(h.file, item, AG4_ITEM_KEY, nullptr, 0, &needed, nullptr);
    std::string out(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_item_string(h.file, item, AG4_ITEM_KEY, out.data(), needed, &needed, nullptr) == AG4_OK);
    while (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

struct Pic {
    int64_t id = 0, tag = 0, item = 0;
    int32_t type = -1, format = 0, width = 0, height = 0, depth = 0;
    std::string mime, description;
    Bytes data;
};

std::string picture_string(const Handle& h, int64_t id, int32_t which) {
    int32_t needed = 0;
    ag4_get_picture_string(h.file, id, which, nullptr, 0, &needed, nullptr);
    std::string out(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_picture_string(h.file, id, which, out.data(), needed, &needed, nullptr) == AG4_OK);
    while (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

std::vector<Pic> pictures(const Handle& h) {
    int32_t n = 0;
    REQUIRE(ag4_list_pictures(h.file, nullptr, 0, &n, nullptr) == AG4_OK);
    std::vector<int64_t> ids(static_cast<size_t>(n));
    if (n > 0) REQUIRE(ag4_list_pictures(h.file, ids.data(), n, &n, nullptr) == AG4_OK);
    std::vector<Pic> out;
    for (const int64_t id : ids) {
        Pic p;
        p.id = id;
        ag4_picture_info info{};
        info.struct_size = sizeof info;
        REQUIRE(ag4_get_picture_info(h.file, id, &info, nullptr) == AG4_OK);
        p.tag = info.tag_id;
        p.item = info.item_id;
        p.type = info.type;
        p.format = info.image_format;
        p.width = info.width;
        p.height = info.height;
        p.depth = info.depth;
        p.mime = picture_string(h, id, AG4_PICTURE_TEXT_MIME);
        p.description = picture_string(h, id, AG4_PICTURE_TEXT_DESCRIPTION);
        int32_t needed = 0;
        ag4_read_picture(h.file, id, nullptr, nullptr, 0, &needed, nullptr);
        p.data.resize(static_cast<size_t>(needed));
        REQUIRE(ag4_read_picture(h.file, id, nullptr, reinterpret_cast<uint8_t*>(p.data.data()), needed, &needed, nullptr) == AG4_OK);
        out.push_back(std::move(p));
    }
    return out;
}

std::vector<Pic> pictures_of(const std::string& path) {
    Handle back;
    REQUIRE(open(back, path) == AG4_OK);
    return pictures(back);
}

// The picture as the plan says it reads back: the type, the media type of the table (an APE cover item holds none: `ape`), the description, the bytes, and
// the format and size of cases.inc.
void check_picture(const Pic& p, int32_t type, const std::string& description, const std::string& image_name, bool ape = false) {
    const ImageCase& c = image_case(image_name);
    CHECK(p.type == type);
    CHECK(p.mime == (ape ? std::string() : mime_of(c.format)));
    CHECK(p.description == description);
    CHECK(p.data == image(image_name));
    CHECK(p.format == c.format);
    CHECK(p.width == c.width);
    CHECK(p.height == c.height);
    CHECK(p.depth == c.depth);
}

// ---- the files

Bytes cat(std::initializer_list<Bytes> parts) { return wc::mb::cat(parts); }

Bytes text_of(const std::string& s) {
    Bytes b;
    for (const char c : s) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    return b;
}

Bytes text_frame(const char* id, const std::string& value, int version) { return ib::frame(id, cat({ib::b({0}), text_of(value)}), 0, version); }

// APIC in ISO-8859-1 (ID3v2.3.0 4.15, ID3v2.4.0 4.14).
Bytes apic_frame(int version, const std::string& mime, int type, const std::string& description, const Bytes& data) {
    return ib::frame("APIC", cat({ib::b({0}), text_of(mime), ib::b({0, type}), text_of(description), ib::b({0}), data}), 0, version);
}

Bytes id3v2(int version, std::initializer_list<Bytes> frames, size_t padding = 256) { return ib::tag_bytes(version, 0, cat(frames), padding); }

Bytes le32(uint32_t v) {
    Bytes b;
    wc::put_le32(b, v);
    return b;
}

// An APE item and an APE tag (footer, and a header when asked; version 1000 or 2000).
Bytes ape_item(const std::string& key, const Bytes& value, uint32_t flags = 0) { return cat({le32(static_cast<uint32_t>(value.size())), le32(flags), text_of(key), ib::b({0}), value}); }

Bytes ape_block(uint32_t version, uint32_t size, uint32_t count, uint32_t flags) {
    Bytes b = text_of("APETAGEX");
    for (const uint32_t v : {version, size, count, flags}) wc::put_le32(b, v);
    b.resize(32, std::byte{0});
    return b;
}

Bytes ape_tag(uint32_t version, const std::vector<Bytes>& items, bool header = false) {
    Bytes body;
    for (const Bytes& i : items) body.insert(body.end(), i.begin(), i.end());
    const uint32_t size = static_cast<uint32_t>(body.size() + 32);
    const uint32_t count = static_cast<uint32_t>(items.size());
    if (!header) return cat({body, ape_block(version, size, count, 0)});
    return cat({ape_block(version, size, count, 0xA0000000u), body, ape_block(version, size, count, 0x80000000u)});
}

Bytes cover_value(const std::string& name, const Bytes& data) { return cat({text_of(name), ib::b({0}), data}); }

const Bytes& audio() {
    static const Bytes a = wc::audio_10000();
    return a;
}

Bytes wav_of(const std::vector<rb::Chunk>& middle, const Bytes& front = {}) {
    std::vector<rb::Chunk> cs{rb::fmt_pcm(2, 44100, 16)};
    cs.insert(cs.end(), middle.begin(), middle.end());
    cs.push_back(rb::data(rb::pcm_payload(100, 2, 16)));
    return cat({front, rb::file(rb::Form::Riff, cs)});
}

Bytes aiff_of(const std::vector<rb::Chunk>& middle, const Bytes& front = {}) {
    std::vector<rb::Chunk> cs{rb::comm(2, 100, 16, 44100)};
    cs.insert(cs.end(), middle.begin(), middle.end());
    cs.push_back(rb::ssnd(rb::pcm_payload(100, 2, 16, true, true)));
    return cat({front, rb::file(rb::Form::Aiff, cs)});
}

Bytes flac_of(const std::vector<fbl::Block>& blocks, const Bytes& front = {}) { return cat({front, flacwrite::flac_stream(blocks)}); }

fbl::Block picture_block(uint32_t type, const std::string& description, const std::string& image_name) {
    const ImageCase& c = image_case(image_name);
    return fbl::picture(type, mime_of(c.format), description, static_cast<uint32_t>(c.width), static_cast<uint32_t>(c.height), static_cast<uint32_t>(c.depth), 0, image(image_name));
}

// The chunks of a form but `skip`, as (id, payload): what a save of the named tag must not touch.
std::vector<std::pair<std::string, Bytes>> wav_chunks_but(const Bytes& f, const std::set<std::string>& skip) {
    std::vector<std::pair<std::string, Bytes>> out;
    for (const wavwrite::ParsedChunk& c : wavwrite::parse_form(f, 0).chunks)
        if (!skip.count(c.id)) out.emplace_back(c.id, wavwrite::payload(f, c));
    return out;
}

std::vector<std::pair<std::string, Bytes>> aiff_chunks_but(const Bytes& f, const std::set<std::string>& skip) {
    std::vector<std::pair<std::string, Bytes>> out;
    for (const aiffwrite::ParsedChunk& c : aiffwrite::parse_form(f, 0).chunks)
        if (!skip.count(c.id)) out.emplace_back(c.id, aiffwrite::payload(f, c));
    return out;
}

Bytes tail(const Bytes& b, size_t n) { return Bytes(b.end() - static_cast<std::ptrdiff_t>(n), b.end()); }

}  // namespace

// ---- 1 to 4: an add reads back

TEST_CASE("pictures: an add into an ID3v2 tag of an MPEG audio file, v2.3 and v2.4, existing and new, reads back; the audio and ID3v1 stay", "[tag-edit][picture]") {
    for (const int version : {3, 4})
        for (const bool existing : {true, false}) {
            INFO("version " << version << (existing ? ", existing tag" : ", new tag"));
            const Bytes back = wc::id3v1_tag();
            const Bytes original = cat({existing ? id3v2(version, {text_frame("TIT2", "Song", version)}) : Bytes{}, audio(), back});
            Disk d(original);
            Handle h;
            REQUIRE(open(h, d.path) == AG4_OK);
            const int32_t type = version == 3 ? AG4_TAG_ID3V2_3 : AG4_TAG_ID3V2_4;
            const int64_t tag = existing ? tag_of_type(h, type) : new_tag(h, type);
            REQUIRE(tag != 0);
            int64_t id = 0;
            REQUIRE(add(h, tag, AG4_PICTURE_FRONT_COVER, "Front", image("rgb.png"), &id) == AG4_OK);
            CHECK(id > 0);
            int64_t second = 0;
            REQUIRE(add(h, tag, AG4_PICTURE_BACK_COVER, nullptr, image("baseline.jpg"), &second) == AG4_OK);   // a NULL description is ""
            CHECK(second > id);
            REQUIRE(saved(save(h)));
            const Bytes after = d.contents();
            CHECK(tail(after, audio().size() + back.size()) == tail(original, audio().size() + back.size()));
            const std::vector<Pic> p = pictures_of(d.path);
            REQUIRE(p.size() == 2);
            check_picture(p[0], AG4_PICTURE_FRONT_COVER, "Front", "rgb.png");
            check_picture(p[1], AG4_PICTURE_BACK_COVER, "", "baseline.jpg");
        }
}

TEST_CASE("pictures: an add into a v2.2 tag: the tag is written in the configured version, its PIC kept", "[tag-edit][picture]") {
    const Bytes pic22 = ib::frame22("PIC", cat({ib::b({0}), text_of("PNG"), ib::b({3}), text_of("old"), ib::b({0}), image("rgba.png")}));
    Disk d(cat({ib::tag_bytes(2, 0, cat({ib::frame22("TT2", cat({ib::b({0}), text_of("Song")})), pic22}), 64), audio()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_2);
    REQUIRE(tag != 0);
    std::string m;
    CHECK(add(h, tag, AG4_PICTURE_FRONT_COVER, "old", image("rgb.png"), nullptr, &m) == AG4_ALREADY_EXISTS);   // the PIC under its converted name (P8)
    REQUIRE(add(h, tag, AG4_PICTURE_BACK_COVER, "new", image("rgb.png")) == AG4_OK);
    REQUIRE(saved(save(h)));
    const std::vector<Pic> p = pictures_of(d.path);
    REQUIRE(p.size() == 2);
    check_picture(p[0], AG4_PICTURE_FRONT_COVER, "old", "rgba.png");
    check_picture(p[1], AG4_PICTURE_BACK_COVER, "new", "rgb.png");
}

TEST_CASE("pictures: an add into an APE v2 tag at the end of an MPEG audio file, existing and new; an empty description is cover.<ext> (P10, O4)", "[tag-edit][picture]") {
    for (const bool existing : {true, false}) {
        INFO(std::string(existing ? "existing tag" : "new tag"));
        const Bytes front = id3v2(3, {text_frame("TIT2", "Song", 3)});
        const Bytes original = cat({front, audio(), existing ? ape_tag(2000, {ape_item("Title", text_of("Ape title"))}) : Bytes{}});
        Disk d(original);
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = existing ? tag_of_type(h, AG4_TAG_APE2) : new_tag(h, AG4_TAG_APE2);
        REQUIRE(tag != 0);
        REQUIRE(add(h, tag, AG4_PICTURE_FRONT_COVER, "front.png", image("rgb.png")) == AG4_OK);
        int32_t next = AG4_PICTURE_BACK_COVER;
        for (const char* name : {"baseline.jpg", "palette.gif", "rgb.bmp", "rgb.tif", "lossy.webp", "small.avif"}) {   // one per format, each its own type (4 to 9)
            INFO(name);
            REQUIRE(add(h, tag, next++, "", image(name)) == AG4_OK);
        }
        REQUIRE(saved(save(h)));
        const Bytes after = d.contents();
        CHECK(Bytes(after.begin(), after.begin() + static_cast<std::ptrdiff_t>(front.size() + audio().size())) == cat({front, audio()}));
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        const std::vector<Pic> p = pictures(back);
        REQUIRE(p.size() == 7);
        std::vector<Pic> sorted = p;   // a new tag is sorted by size (N14): find each by its type
        std::sort(sorted.begin(), sorted.end(), [](const Pic& a, const Pic& b) { return a.type < b.type; });
        check_picture(sorted[0], AG4_PICTURE_FRONT_COVER, "front.png", "rgb.png", true);
        int32_t type = 4;
        for (const char* name : {"baseline.jpg", "palette.gif", "rgb.bmp", "rgb.tif", "lossy.webp", "small.avif"}) {
            INFO(name);
            check_picture(sorted[static_cast<size_t>(type - 3)], type, "cover." + extension_of(image_case(name).format), name, true);
            ++type;
        }
        CHECK(item_key(back, sorted[0].item) == "Cover Art (Front)");
        CHECK(item_key(back, sorted[1].item) == "Cover Art (Back)");
        if (existing) {   // the new items go behind the items of the tag
            const std::vector<int64_t> items = item_ids(back, tag_of_type(back, AG4_TAG_APE2));
            REQUIRE(items.size() == 8);
            CHECK(item_key(back, items[0]) == "Title");
            CHECK(item_key(back, items[1]) == "Cover Art (Front)");
        }
    }
}

TEST_CASE("pictures: HEIF of an HEVC brand is image/heic, of mif1 image/heif, and the APE default name follows (owner decision 3)", "[tag-edit][picture]") {
    Disk d(audio());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t ape = new_tag(h, AG4_TAG_APE2);
    const int64_t id3 = new_tag(h, AG4_TAG_ID3V2_4);
    REQUIRE(add(h, ape, AG4_PICTURE_FRONT_COVER, "", heif_head("heic")) == AG4_OK);
    REQUIRE(add(h, ape, AG4_PICTURE_BACK_COVER, "", heif_head("mif1")) == AG4_OK);
    REQUIRE(add(h, id3, AG4_PICTURE_FRONT_COVER, "a", heif_head("heix")) == AG4_OK);
    REQUIRE(add(h, id3, AG4_PICTURE_BACK_COVER, "b", heif_head("mif1")) == AG4_OK);
    REQUIRE(saved(save(h)));
    std::vector<std::pair<std::string, std::string>> got;
    for (const Pic& p : pictures_of(d.path)) got.emplace_back(p.mime, p.description);
    std::sort(got.begin(), got.end());
    // an APE cover item holds no media type: its file name shows the extension
    const std::vector<std::pair<std::string, std::string>> want = {{"", "cover.heic"}, {"", "cover.heif"}, {"image/heic", "a"}, {"image/heif", "b"}};
    CHECK(got == want);
}

TEST_CASE("pictures: an add into the id3 chunk of a WAV file and the ID3 chunk of an AIFF file, existing and new; the other chunks stay", "[tag-edit][picture]") {
    for (const bool aiff : {false, true})
        for (const bool existing : {true, false}) {
            INFO((aiff ? "AIFF" : "WAV") << (existing ? ", existing chunk" : ", new chunk"));
            std::vector<rb::Chunk> middle{rb::Chunk{"JUNK", Bytes(10), {}}};
            if (existing) middle.push_back(rb::id3(id3v2(3, {text_frame("TIT2", "Chunk", 3)}, 16), aiff));
            const Bytes original = aiff ? aiff_of(middle) : wav_of(middle);
            Disk d(original, aiff ? "song.aiff" : "song.wav");
            Handle h;
            REQUIRE(open(h, d.path) == AG4_OK);
            const int64_t tag = existing ? tag_of_type(h, AG4_TAG_ID3V2_IN_CONTAINER) : new_tag(h, AG4_TAG_ID3V2_4);
            REQUIRE(tag != 0);
            REQUIRE(add(h, tag, AG4_PICTURE_MEDIA, "disc", image("grey.png")) == AG4_OK);
            REQUIRE(saved(save(h)));
            const Bytes after = d.contents();
            const std::set<std::string> named = {"id3 ", "ID3 ", "JUNK"};
            if (aiff) CHECK(aiff_chunks_but(after, named) == aiff_chunks_but(original, named));
            else CHECK(wav_chunks_but(after, named) == wav_chunks_but(original, named));
            const std::vector<Pic> p = pictures_of(d.path);
            REQUIRE(p.size() == 1);
            check_picture(p[0], AG4_PICTURE_MEDIA, "disc", "grey.png");
        }
}

TEST_CASE("pictures: FLAC: an add into a run, a new run by ag4_add_tag, one run at a time (P13; the save comes with the planner of Task 4)", "[tag-edit][picture]") {
    SECTION("an add into a run of the file needs no ag4_add_tag; a second ag4_add_tag is refused while the run stays") {
        Disk d(flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), picture_block(3, "front", "rgb.png"), fbl::padding(100)}), "song.flac");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t run = tag_of_type(h, AG4_TAG_FLAC_PICTURES);
        REQUIRE(run != 0);
        int64_t id = 0;
        CHECK(add(h, run, AG4_PICTURE_BACK_COVER, "back", image("baseline.jpg"), &id) == AG4_OK);
        CHECK(id > 0);
        CHECK(add(h, run, AG4_PICTURE_BACK_COVER, "back", image("baseline.jpg")) == AG4_OK);   // no uniqueness in FLAC (P8)
        int64_t again = 0;
        ag4_error* e = nullptr;
        CHECK(ag4_add_tag(h.file, AG4_TAG_FLAC_PICTURES, &again, &e) == AG4_UNSUPPORTED);
        CHECK(message_of(e) == "the file holds a tag of this type: change that one, or remove it first");
        REQUIRE(ag4_remove_tag(h.file, run, nullptr) == AG4_OK);   // every run removed: a new one is allowed (P13 a)
        const int64_t fresh = new_tag(h, AG4_TAG_FLAC_PICTURES);
        CHECK(add(h, fresh, AG4_PICTURE_FRONT_COVER, "", image("rgb.png")) == AG4_OK);
        CHECK(ag4_add_tag(h.file, AG4_TAG_FLAC_PICTURES, &again, nullptr) == AG4_UNSUPPORTED);   // a second new one
    }
    SECTION("a file without a run: ag4_add_tag and two adds; the Vorbis comment takes none (O6)") {
        Disk d(flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), fbl::padding(100)}), "song.flac");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        std::string m;
        CHECK(add(h, tag_of_type(h, AG4_TAG_VORBIS_COMMENT), AG4_PICTURE_FRONT_COVER, "", image("rgb.png"), nullptr, &m) == AG4_UNSUPPORTED);
        CHECK(m == "the Vorbis comment takes no picture: in a FLAC file pictures go into PICTURE blocks (ag4_add_tag with AG4_TAG_FLAC_PICTURES makes a run where the file has none), an ID3v2 tag or an APE v2 tag");
        const int64_t run = new_tag(h, AG4_TAG_FLAC_PICTURES);
        CHECK(add(h, run, AG4_PICTURE_FRONT_COVER, "", image("rgb.png")) == AG4_OK);
        CHECK(add(h, run, AG4_PICTURE_FRONT_COVER, "", image("grey.png")) == AG4_OK);
        int64_t again = 0;
        CHECK(ag4_add_tag(h.file, AG4_TAG_FLAC_PICTURES, &again, nullptr) == AG4_UNSUPPORTED);
        // the held picture bytes and descriptions (P15)
        CHECK(h.file->tag_edits.held_picture_bytes() == image("rgb.png").size() + image("grey.png").size());
    }
    SECTION("P11: a block holds 16 MiB - 1 bytes") {
        Disk d(flac_of({fbl::padding(100)}), "song.flac");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t run = new_tag(h, AG4_TAG_FLAC_PICTURES);
        std::string m;
        // the payload is 32 bytes, "image/png" (9) and the description, then the data: 0xFFFFFF in all is the largest
        const std::string description = "abc";
        const size_t largest = 0xFFFFFF - 32 - 9 - description.size();
        CHECK(add(h, run, AG4_PICTURE_FRONT_COVER, description.c_str(), big_png(largest + 1), nullptr, &m) == AG4_VALUE_TOO_LARGE);
        CHECK(m.find("16777215") != std::string::npos);
        CHECK(add(h, run, AG4_PICTURE_FRONT_COVER, description.c_str(), big_png(largest)) == AG4_OK);
        // the same picture in an ID3v2 tag is no PICTURE block: its size need not be read
        Disk mp3(audio());
        Handle m3;
        REQUIRE(open(m3, mp3.path) == AG4_OK);
        CHECK(add(m3, new_tag(m3, AG4_TAG_ID3V2_3), AG4_PICTURE_FRONT_COVER, "", jpeg_without_size()) == AG4_OK);
    }
}

// ---- 5: P5, where a picture goes

TEST_CASE("pictures: P5: the tags that take no picture are refused at the call, each message names the tag", "[tag-edit][picture]") {
    const auto refused = [](Handle& h, int64_t tag, const std::string& message) {
        std::string m;
        CHECK(add(h, tag, AG4_PICTURE_FRONT_COVER, "", image("rgb.png"), nullptr, &m) == AG4_UNSUPPORTED);
        CHECK(m == message);
        int32_t changed = 1;
        REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
        CHECK(changed == 0);
        CHECK(h.file->tag_edits.held_picture_bytes() == 0);
    };
    const std::string mpeg = "in an MPEG audio file pictures go into an ID3v2 tag or an APE v2 tag";
    SECTION("MPEG: APE v1, ID3v1, Lyrics3") {
        const std::string lyr = "LYRICSBEGINLYR00005hello";
        const Bytes lyrics = text_of(lyr + "0000" + std::to_string(lyr.size()) + "LYRICS200");
        {
            Disk d(cat({audio(), ape_tag(1000, {ape_item("Title", text_of("t"))})}));
            Handle h;
            REQUIRE(open(h, d.path) == AG4_OK);
            refused(h, tag_of_type(h, AG4_TAG_APE1), "an APE v1 tag knows no binary items: it takes no picture (" + mpeg + ")");
        }
        {
            Disk d(cat({audio(), lyrics, wc::id3v1_tag()}));
            Handle h;
            REQUIRE(open(h, d.path) == AG4_OK);
            refused(h, tag_of_type(h, AG4_TAG_ID3V1), "an ID3v1 tag takes no picture: " + mpeg);
            refused(h, tag_of_type(h, AG4_TAG_LYRICS3V2), "Lyrics3 tags are read and can be removed, not written: use the field Lyrics of an ID3v2 or APE tag");
        }
    }
    SECTION("WAV: the INFO list, bext, an APE v1 tag behind the form") {
        rb::BextSpec bext;
        Disk d(cat({wav_of({rb::list("INFO", {rb::zstr("INAM", "x")}), rb::bext(bext)}, id3v2(3, {text_frame("TIT2", "Front", 3)})), ape_tag(1000, {ape_item("Title", text_of("t"))})}), "song.wav");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const std::string wav = "in a WAV file pictures go into the id3 chunk, an ID3v2 tag or an APE v2 tag";
        refused(h, tag_of_type(h, AG4_TAG_RIFF_INFO), "an INFO list takes no picture: " + wav);
        refused(h, tag_of_type(h, AG4_TAG_RIFF_BEXT), "the bext chunk takes no picture: " + wav);
        refused(h, tag_of_type(h, AG4_TAG_APE1), "an APE v1 tag knows no binary items: it takes no picture (" + wav + ")");
    }
    SECTION("AIFF: the text chunks") {
        Disk d(aiff_of({rb::text("NAME", "x")}, id3v2(4, {text_frame("TIT2", "Front", 4)})), "song.aiff");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const std::string aiff = "in an AIFF file pictures go into the ID3 chunk, an ID3v2 tag or an APE v2 tag";
        refused(h, tag_of_type(h, AG4_TAG_AIFF_TEXT), "a run of AIFF text chunks takes no picture: " + aiff);
    }
    SECTION("FLAC: the Vorbis comment") {
        Disk d(flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), fbl::padding(100)}, id3v2(3, {text_frame("TIT2", "Front", 3)})), "song.flac");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const std::string flac = "in a FLAC file pictures go into PICTURE blocks (ag4_add_tag with AG4_TAG_FLAC_PICTURES makes a run where the file has none), an ID3v2 tag or an APE v2 tag";
        refused(h, tag_of_type(h, AG4_TAG_VORBIS_COMMENT), "the Vorbis comment takes no picture: " + flac);
    }
    SECTION("a damaged ID3v2 tag and a damaged APE tag (rule 9)") {
        // behind TIT2 the bytes "hello wo" stand where a frame header should begin: the walk ends there, and the tag is damaged
        Bytes ape = wc::ape_tag("Title", "Ape title");
        ape[0] = std::byte{0xFF};
        ape[1] = std::byte{0xFF};
        Disk d(cat({ib::tag_bytes(3, 0, cat({text_frame("TIT2", "Song", 3), text_of("hello world, no frame here")}), 0), audio(), ape}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        ag4_tag_info info{};
        info.struct_size = sizeof info;
        REQUIRE(ag4_get_tag_info(h.file, tag_of_type(h, AG4_TAG_ID3V2_3), &info, nullptr) == AG4_OK);
        REQUIRE(info.damaged == 1);
        refused(h, tag_of_type(h, AG4_TAG_ID3V2_3), "the ID3v2 tag is damaged: it can be removed, not changed");
        refused(h, tag_of_type(h, AG4_TAG_APE2), "the APE tag is damaged: it can be removed, not changed");
    }
}

// ---- 6: P6, the arguments

TEST_CASE("pictures: P6: the arguments, the format and the size limit", "[tag-edit][picture]") {
    Options small({{AG4_OPT_MAX_PICTURE_SIZE, 1024}});   // the smallest the option takes
    Disk d(audio());
    Handle h;
    REQUIRE(open(h, d.path, &small.call) == AG4_OK);
    const int64_t tag = new_tag(h, AG4_TAG_ID3V2_4);
    const Bytes png = image("rgb.png");
    REQUIRE(png.size() <= 1024);
    const auto* bytes = reinterpret_cast<const uint8_t*>(png.data());
    const auto size = static_cast<int32_t>(png.size());
    int64_t id = -7;
    CHECK(ag4_add_picture(nullptr, tag, 3, "", bytes, size, &id, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_add_picture(h.file, tag, 3, "", nullptr, size, &id, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_add_picture(h.file, tag, 3, "", bytes, 0, &id, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_add_picture(h.file, tag, 3, "", bytes, -1, &id, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_add_picture(h.file, tag, 21, "", bytes, size, &id, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_add_picture(h.file, tag, -1, "", bytes, size, &id, nullptr) == AG4_INVALID_ARGUMENT);
    std::string m;
    CHECK(add(h, tag, 3, "bad\xFF", png, &id) == AG4_INVALID_ARGUMENT);
    CHECK(add(h, tag, 3, "", big_png(1025), &id, &m) == AG4_LIMIT_EXCEEDED);
    CHECK(m == "the picture of 1025 bytes is above MaxPictureSize (1024)");
    CHECK(id == -7);   // no refusal hands out an ID
    CHECK(add(h, 999999, 3, "", png, &id) == AG4_NOT_FOUND);
    int32_t changed = 1;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 1);   // the new tag only
    CHECK(h.file->tag_edits.held_picture_bytes() == 0);
    CHECK(add(h, tag, 0, "limit", big_png(1024)) == AG4_OK);   // the limit itself
    CHECK(ag4_add_picture(h.file, tag, 20, nullptr, bytes, size, nullptr, nullptr) == AG4_OK);   // the type 20, a NULL description and a NULL picture_id
}

TEST_CASE("pictures: P6: a description above MaxTagSize is refused", "[tag-edit][picture]") {
    Options small({{AG4_OPT_MAX_TAG_SIZE, 4096}});
    Disk d(audio());
    Handle h;
    REQUIRE(open(h, d.path, &small.call) == AG4_OK);
    const int64_t tag = new_tag(h, AG4_TAG_ID3V2_4);
    const std::string long_text(4097, 'a');
    CHECK(add(h, tag, 3, long_text.c_str(), image("rgb.png")) == AG4_LIMIT_EXCEEDED);
    CHECK(add(h, tag, 3, std::string(4096, 'a').c_str(), image("rgb.png")) == AG4_OK);
}

// ---- 7: P8, P9, the uniqueness

TEST_CASE("pictures: P8: a second APIC with a description of the tag is AG4_ALREADY_EXISTS, judged after the changes so far", "[tag-edit][picture]") {
    Disk d(cat({id3v2(3, {apic_frame(3, "image/png", 3, "", image("rgb.png")), apic_frame(3, "image/png", 4, "Back", image("grey.png"))}), audio()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const std::vector<Pic> before = pictures(h);
    REQUIRE(before.size() == 2);
    std::string m;
    CHECK(add(h, tag, AG4_PICTURE_FRONT_COVER, "", image("baseline.jpg"), nullptr, &m) == AG4_ALREADY_EXISTS);   // "" counts
    CHECK(m == "the ID3v2 tag holds a picture with the description \"\" (the picture ID " + std::to_string(before[0].id) + "): remove it first");
    CHECK(add(h, tag, AG4_PICTURE_FRONT_COVER, "Back", image("baseline.jpg"), nullptr, &m) == AG4_ALREADY_EXISTS);
    CHECK(m.find("(the picture ID " + std::to_string(before[1].id) + ")") != std::string::npos);
    CHECK(add(h, tag, AG4_PICTURE_FRONT_COVER, "back", image("baseline.jpg")) == AG4_OK);   // with regard to case
    int64_t added = 0;
    REQUIRE(add(h, tag, AG4_PICTURE_FRONT_COVER, "x", image("baseline.jpg"), &added) == AG4_OK);
    CHECK(add(h, tag, AG4_PICTURE_BACK_COVER, "x", image("rgb.png"), nullptr, &m) == AG4_ALREADY_EXISTS);   // an added one holds its place too
    CHECK(m == "the ID3v2 tag holds a picture with the description \"x\" (the picture ID " + std::to_string(added) + "): remove it first");
    // add, remove the added one, add again; remove and add of a description of the file (P19)
    REQUIRE(remove_picture(h, added) == AG4_OK);
    CHECK(add(h, tag, AG4_PICTURE_BACK_COVER, "x", image("rgb.png")) == AG4_OK);
    REQUIRE(remove_picture(h, before[1].id) == AG4_OK);
    CHECK(add(h, tag, AG4_PICTURE_BACK_COVER, "Back", image("palette.gif")) == AG4_OK);
    REQUIRE(saved(save(h)));
    std::vector<std::string> got;
    for (const Pic& p : pictures_of(d.path)) got.push_back(p.description + "|" + p.mime);
    const std::vector<std::string> want = {"|image/png", "back|image/jpeg", "x|image/png", "Back|image/gif"};   // the replaced one goes to the end (P7)
    CHECK(got == want);
}

TEST_CASE("pictures: P8: a frame the reader could not decode holds no description", "[tag-edit][picture]") {
    // an APIC with the encryption flag of ID3v2.4 (bit 2 of the second flag byte) and the method byte: opaque, its description unknown
    const Bytes body = cat({ib::b({0x80}), ib::b({0}), text_of("image/png"), ib::b({0, 3, 0}), image("rgb.png")});
    Disk d(cat({ib::tag_bytes(4, 0, ib::frame("APIC", body, 0x0004, 4), 64), audio()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    CHECK(add(h, tag_of_type(h, AG4_TAG_ID3V2_4), AG4_PICTURE_FRONT_COVER, "", image("rgb.png")) == AG4_OK);
}

TEST_CASE("pictures: P8: in an APE tag the cover key is unique without regard to case, against an item of any kind", "[tag-edit][picture]") {
    Disk d(cat({audio(), ape_tag(2000, {ape_item("Cover Art (Back)", cover_value("b.png", image("rgb.png")), 2), ape_item("COVER ART (LEAFLET)", text_of("x"), 2)})}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_APE2);
    const std::vector<Pic> before = pictures(h);
    REQUIRE(before.size() == 1);
    std::string m;
    CHECK(add(h, tag, AG4_PICTURE_BACK_COVER, "", image("grey.png"), nullptr, &m) == AG4_ALREADY_EXISTS);
    CHECK(m == "the APE tag holds the item Cover Art (Back) (the item ID " + std::to_string(before[0].item) + ", the picture ID " + std::to_string(before[0].id) + "): remove it first");
    CHECK(add(h, tag, AG4_PICTURE_LEAFLET, "", image("grey.png"), nullptr, &m) == AG4_ALREADY_EXISTS);   // a binary item that is no picture (not the exact case)
    int64_t text = 0;
    REQUIRE(ag4_set_item_text(h.file, tag, "cover art (front)", nullptr, nullptr, "a text", &text, nullptr) == AG4_OK);
    CHECK(add(h, tag, AG4_PICTURE_FRONT_COVER, "", image("grey.png"), nullptr, &m) == AG4_ALREADY_EXISTS);   // a text item this set made
    CHECK(m == "the APE tag holds the item cover art (front) (the item ID " + std::to_string(text) + "): remove it first");
    int64_t added = 0;
    REQUIRE(add(h, tag, AG4_PICTURE_MEDIA, "", image("grey.png"), &added) == AG4_OK);
    CHECK(add(h, tag, AG4_PICTURE_MEDIA, "other", image("rgb.png"), nullptr, &m) == AG4_ALREADY_EXISTS);   // the type decides the key
    CHECK(ag4_set_item_text(h.file, tag, "Cover Art (Media)", nullptr, nullptr, "t", nullptr, nullptr) == AG4_UNSUPPORTED);   // ape_item_now sees the add (P4)
    // the replace of a picture of the file and of the text item (P19)
    REQUIRE(remove_picture(h, before[0].id) == AG4_OK);
    CHECK(add(h, tag, AG4_PICTURE_BACK_COVER, "new.jpg", image("baseline.jpg")) == AG4_OK);
    REQUIRE(ag4_remove_item(h.file, text, nullptr) == AG4_OK);
    CHECK(add(h, tag, AG4_PICTURE_FRONT_COVER, "", image("rgb.png")) == AG4_OK);
    REQUIRE(saved(save(h)));
    std::vector<std::string> got;
    for (const Pic& p : pictures_of(d.path)) got.push_back(std::to_string(p.type) + "|" + p.description);
    const std::vector<std::string> want = {"6|cover.png", "4|new.jpg", "3|cover.png"};
    CHECK(got == want);
}

// ---- 8: P1, P2, P3

TEST_CASE("pictures: P1: ag4_remove_picture and ag4_remove_item of its item are one removal; P2: the reads show the file as analysed", "[tag-edit][picture]") {
    Disk d(cat({id3v2(4, {apic_frame(4, "image/png", 3, "a", image("rgb.png")), apic_frame(4, "image/png", 4, "b", image("grey.png")), text_frame("TIT2", "t", 4)}), audio()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const std::vector<Pic> p = pictures(h);
    REQUIRE(p.size() == 2);
    REQUIRE(remove_picture(h, p[0].id) == AG4_OK);
    CHECK(ag4_remove_item(h.file, p[0].item, nullptr) == AG4_NOT_FOUND);
    CHECK(remove_picture(h, p[0].id) == AG4_NOT_FOUND);
    REQUIRE(ag4_remove_item(h.file, p[1].item, nullptr) == AG4_OK);
    CHECK(remove_picture(h, p[1].id) == AG4_NOT_FOUND);
    CHECK(pictures(h).size() == 2);   // P2: still read as analysed
    int64_t added = 0;
    REQUIRE(add(h, tag_of_type(h, AG4_TAG_ID3V2_4), AG4_PICTURE_OTHER, "c", image("palette.png"), &added) == AG4_OK);
    ag4_picture_info info{};
    info.struct_size = sizeof info;
    CHECK(ag4_get_picture_info(h.file, added, &info, nullptr) == AG4_NOT_FOUND);   // P2: a provisional ID is no picture of the model
    CHECK(pictures(h).size() == 2);
    CHECK(remove_picture(h, 999999) == AG4_NOT_FOUND);
    CHECK(remove_picture(h, -1) == AG4_NOT_FOUND);
    CHECK(remove_picture(h, tag_of_type(h, AG4_TAG_ID3V2_4)) == AG4_NOT_FOUND);   // a tag ID is no picture
    CHECK(ag4_remove_picture(nullptr, p[0].id, nullptr) == AG4_INVALID_ARGUMENT);
    REQUIRE(saved(save(h)));
    const std::vector<Pic> after = pictures_of(d.path);
    REQUIRE(after.size() == 1);
    check_picture(after[0], AG4_PICTURE_OTHER, "c", "palette.png");
}

TEST_CASE("pictures: P1: no item call changes a picture, by its item or by the ID of an add", "[tag-edit][picture]") {
    Disk d(cat({id3v2(3, {apic_frame(3, "image/png", 3, "a", image("rgb.png"))}), audio(), ape_tag(2000, {ape_item("Cover Art (Front)", cover_value("f.png", image("rgb.png")), 2)})}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const std::string text = "a picture is replaced by ag4_remove_picture and ag4_add_picture";
    const int64_t id3 = tag_of_type(h, AG4_TAG_ID3V2_3);
    int64_t added = 0;
    REQUIRE(add(h, id3, AG4_PICTURE_BACK_COVER, "b", image("rgb.png"), &added) == AG4_OK);
    std::vector<int64_t> items;
    for (const Pic& p : pictures(h)) items.push_back(p.item);
    items.push_back(added);
    for (const int64_t item : items) {
        INFO(item);
        ag4_error* e = nullptr;
        CHECK(ag4_replace_item_text(h.file, item, "x", &e) == AG4_UNSUPPORTED);
        CHECK(message_of(e) == text);
        e = nullptr;
        CHECK(ag4_append_item_text(h.file, item, "x", &e) == AG4_UNSUPPORTED);
        CHECK(message_of(e) == text);
    }
}

TEST_CASE("pictures: P3: an added picture removed again is a tombstone: its ID is gone, its bytes are released, the uniqueness no longer sees it", "[tag-edit][picture]") {
    Disk d(audio());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = new_tag(h, AG4_TAG_ID3V2_4);
    int64_t a = 0, b = 0;
    REQUIRE(add(h, tag, 3, "a", image("rgb.png"), &a) == AG4_OK);
    REQUIRE(add(h, tag, 4, "b", image("grey.png"), &b) == AG4_OK);
    CHECK(h.file->tag_edits.held_picture_bytes() == image("rgb.png").size() + 1 + image("grey.png").size() + 1);
    REQUIRE(remove_picture(h, a) == AG4_OK);
    CHECK(h.file->tag_edits.held_picture_bytes() == image("grey.png").size() + 1);
    CHECK(remove_picture(h, a) == AG4_NOT_FOUND);
    CHECK(ag4_remove_item(h.file, a, nullptr) == AG4_NOT_FOUND);
    REQUIRE(ag4_remove_item(h.file, b, nullptr) == AG4_OK);   // the same by the item call, never a second change
    CHECK(remove_picture(h, b) == AG4_NOT_FOUND);
    CHECK(h.file->tag_edits.held_picture_bytes() == 0);
    // the changes hold the two tombstones and nothing else, their bytes freed
    const ag4::TagEdit* e = h.file->tag_edits.find(static_cast<uint64_t>(tag));
    REQUIRE(e != nullptr);
    REQUIRE(e->changes.size() == 2);
    for (const ag4::TagChange& c : e->changes) {
        const auto& item = std::get<ag4::ItemChange>(c);
        CHECK(item.op == ag4::ItemOp::AddPicture);
        CHECK(item.withdrawn);
        CHECK(item.bytes.capacity() == 0);
    }
    CHECK(add(h, tag, 3, "a", image("rgb.png")) == AG4_OK);
    CHECK(ag4::pictures_after_changes(*h.file) == 1);
}

TEST_CASE("pictures: a picture of a removed tag is not found, and ag4_remove_tag releases the pictures added to it", "[tag-edit][picture]") {
    Disk d(cat({id3v2(3, {apic_frame(3, "image/png", 3, "a", image("rgb.png"))}), audio()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    const std::vector<Pic> p = pictures(h);
    REQUIRE(p.size() == 1);
    int64_t added = 0;
    REQUIRE(add(h, tag, 4, "b", image("grey.png"), &added) == AG4_OK);
    const int64_t fresh = new_tag(h, AG4_TAG_APE2);
    REQUIRE(add(h, fresh, 4, "", image("grey.png")) == AG4_OK);
    REQUIRE(ag4_remove_tag(h.file, tag, nullptr) == AG4_OK);
    CHECK(h.file->tag_edits.held_picture_bytes() == image("grey.png").size());
    CHECK(remove_picture(h, p[0].id) == AG4_NOT_FOUND);
    CHECK(remove_picture(h, added) == AG4_NOT_FOUND);
    CHECK(add(h, tag, 3, "c", image("rgb.png")) == AG4_NOT_FOUND);
    REQUIRE(ag4_remove_tag(h.file, fresh, nullptr) == AG4_OK);
    CHECK(h.file->tag_edits.held_picture_bytes() == 0);
    CHECK(ag4::pictures_after_changes(*h.file) == 0);
}

TEST_CASE("pictures: FLAC: ag4_remove_item and ag4_remove_picture of a PICTURE block are one removal at the call (P1)", "[tag-edit][picture]") {
    Disk d(flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), picture_block(3, "a", "rgb.png"), picture_block(4, "b", "grey.png"), fbl::padding(100)}), "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const std::vector<Pic> p = pictures(h);
    REQUIRE(p.size() == 2);
    CHECK(ag4_replace_item_text(h.file, p[0].item, "x", nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_remove_item(h.file, p[0].item, nullptr) == AG4_OK);
    CHECK(remove_picture(h, p[0].id) == AG4_NOT_FOUND);
    REQUIRE(remove_picture(h, p[1].id) == AG4_OK);
    CHECK(ag4_remove_item(h.file, p[1].item, nullptr) == AG4_NOT_FOUND);
    CHECK(ag4::pictures_after_changes(*h.file) == 0);
    const ag4::TagEdit* e = h.file->tag_edits.find(static_cast<uint64_t>(p[0].tag));
    REQUIRE(e != nullptr);
    CHECK(e->changes.size() == 2);   // one Remove each; the planner of Task 4 lays the run out
}

TEST_CASE("pictures: FLAC: a run with a damaged PICTURE block takes no add and no removal of an item at the call (rule 9)", "[tag-edit][picture]") {
    // one good block and one of three bytes, which no PICTURE block can be: the reader keeps the run, marks it damaged and lists the good picture
    Disk d(flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), picture_block(3, "a", "rgb.png"), fbl::block(6, Bytes(3, std::byte{0x55})), fbl::padding(100)}), "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t run = tag_of_type(h, AG4_TAG_FLAC_PICTURES);
    ag4_tag_info info{};
    info.struct_size = sizeof info;
    REQUIRE(ag4_get_tag_info(h.file, run, &info, nullptr) == AG4_OK);
    REQUIRE(info.damaged == 1);
    const std::vector<Pic> p = pictures(h);
    REQUIRE(p.size() == 1);
    ag4_error* e = nullptr;
    CHECK(ag4_remove_item(h.file, p[0].item, &e) == AG4_UNSUPPORTED);
    std::string m = message_of(e);
    CHECK(m == "the run of PICTURE blocks is damaged: it can be removed, not changed");
    m.clear();
    CHECK(add(h, run, AG4_PICTURE_FRONT_COVER, "", image("rgb.png"), nullptr, &m) == AG4_UNSUPPORTED);
    CHECK(m == "the run of PICTURE blocks is damaged: it can be removed, not changed");
    int32_t changed = 1;
    REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
    CHECK(changed == 0);
    CHECK(h.file->tag_edits.held_picture_bytes() == 0);
}

// ---- 9: P15, the limits and the memory

TEST_CASE("pictures: P15: the pictures per file after the changes, at the call and at the save", "[tag-edit][picture]") {
    const Bytes original = cat({id3v2(3, {apic_frame(3, "image/png", 3, "a", image("rgb.png")), apic_frame(3, "image/png", 4, "b", image("grey.png"))}), audio()});
    Disk d(original);
    SECTION("the limit at the count of the file: an add is refused, and accepted after a removal") {
        Options two({{AG4_OPT_MAX_PICTURES_PER_FILE, 2}});
        Handle h;
        REQUIRE(open(h, d.path, &two.call) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
        std::string m;
        CHECK(add(h, tag, 5, "c", image("rgb.png"), nullptr, &m) == AG4_LIMIT_EXCEEDED);
        CHECK(m == "the file would hold 3 pictures, above MaxPicturesPerFile (2)");
        CHECK(h.file->tag_edits.held_picture_bytes() == 0);
        REQUIRE(remove_picture(h, pictures(h)[0].id) == AG4_OK);
        int64_t c = 0;
        CHECK(add(h, tag, 5, "c", image("rgb.png"), &c) == AG4_OK);   // at the limit
        CHECK(add(h, tag, 6, "d", image("rgb.png")) == AG4_LIMIT_EXCEEDED);   // the limit + 1
        REQUIRE(remove_picture(h, c) == AG4_OK);
        CHECK(add(h, tag, 6, "d", image("rgb.png")) == AG4_OK);
        REQUIRE(saved(save(h)));
        CHECK(pictures_of(d.path).size() == 2);
    }
    SECTION("a save whose options lower the limit below the count is refused, the file unchanged") {
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(add(h, tag_of_type(h, AG4_TAG_ID3V2_3), 5, "c", image("rgb.png")) == AG4_OK);
        Options two({{AG4_OPT_MAX_PICTURES_PER_FILE, 2}});
        std::string m;
        CHECK(save(h, nullptr, &two.call, &m) == AG4_LIMIT_EXCEEDED);
        CHECK(m == "the file would hold 3 pictures after the changes, above MaxPicturesPerFile (2)");
        CHECK(d.contents() == original);
        Options three({{AG4_OPT_MAX_PICTURES_PER_FILE, 3}});
        CHECK(saved(save(h, nullptr, &three.call)));
        CHECK(pictures_of(d.path).size() == 3);
    }
}

TEST_CASE("pictures: P15: the held pictures against MaxMemoryPerHandle, released by a removal, a discard and a save", "[tag-edit][picture]") {
    Options mib({{AG4_OPT_MAX_MEMORY_PER_HANDLE, 1024 * 1024}});
    Disk d(audio());
    Handle h;
    REQUIRE(open(h, d.path, &mib.call) == AG4_OK);
    const int64_t tag = new_tag(h, AG4_TAG_ID3V2_4);
    const Bytes kib600 = big_png(600 * 1024);
    int64_t first = 0;
    REQUIRE(add(h, tag, 3, "", kib600, &first) == AG4_OK);
    std::string m;
    CHECK(add(h, tag, 4, "b", kib600, nullptr, &m) == AG4_LIMIT_EXCEEDED);
    CHECK(m.find("MaxMemoryPerHandle (1048576)") != std::string::npos);
    CHECK(h.file->tag_edits.held_picture_bytes() == kib600.size());
    REQUIRE(remove_picture(h, first) == AG4_OK);
    CHECK(add(h, tag, 4, "b", kib600) == AG4_OK);
    REQUIRE(ag4_discard_changes(h.file, nullptr) == AG4_OK);
    CHECK(h.file->tag_edits.held_picture_bytes() == 0);
    int64_t again = new_tag(h, AG4_TAG_ID3V2_4);
    CHECK(add(h, again, 3, "x", big_png(1024 * 1024)) == AG4_LIMIT_EXCEEDED);   // the bytes and the description: one byte over
    CHECK(add(h, again, 3, "x", big_png(1024 * 1024 - 1)) == AG4_OK);          // exactly the limit: the discard left the counter at 0
    CHECK(add(h, again, 4, "", image("rgb.png")) == AG4_LIMIT_EXCEEDED);
    REQUIRE(ag4_discard_changes(h.file, nullptr) == AG4_OK);
    again = new_tag(h, AG4_TAG_ID3V2_4);
    REQUIRE(add(h, again, 3, "", image("rgb.png")) == AG4_OK);
    REQUIRE(saved(save(h)));
    CHECK(h.file->tag_edits.held_picture_bytes() == 0);
    CHECK(add(h, tag_of_type(h, AG4_TAG_ID3V2_4), 4, "y", big_png(1024 * 1024 - 1)) == AG4_OK);   // the save released it
}

TEST_CASE("pictures: P15: a failed save keeps the held pictures", "[tag-edit][picture]") {
    const Bytes original = cat({id3v2(3, {text_frame("TIT2", "t", 3)}, 0), audio()});
    Disk d(original);
    Options in_place({{AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY}});
    Handle h;
    REQUIRE(open(h, d.path, &in_place.call) == AG4_OK);
    REQUIRE(add(h, tag_of_type(h, AG4_TAG_ID3V2_3), 3, "", image("rgb.png")) == AG4_OK);
    CHECK(save(h) == AG4_UNSUPPORTED);   // no room in place
    CHECK(d.contents() == original);
    CHECK(h.file->tag_edits.held_picture_bytes() == image("rgb.png").size());
}

// ---- 10: P7, the description against the ID3v2 encoding

TEST_CASE("pictures: P7: a description ISO-8859-1 cannot hold is refused at the call, and at the save with the save's encoding", "[tag-edit][picture]") {
    const Bytes original = cat({id3v2(4, {text_frame("TIT2", "t", 4)}), audio()});
    Disk d(original);
    {
        Options latin1({{AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_LATIN1}});
        Handle h;
        REQUIRE(open(h, d.path, &latin1.call) == AG4_OK);
        std::string m;
        CHECK(add(h, tag_of_type(h, AG4_TAG_ID3V2_4), 3, "\xE2\x82\xAC", image("rgb.png"), nullptr, &m) == AG4_VALUE_NOT_REPRESENTABLE);
        CHECK(m == "the picture description has a character that ISO-8859-1 (AG4_OPT_ID3V2_ENCODING) cannot hold");
        CHECK(add(h, tag_of_type(h, AG4_TAG_ID3V2_4), 3, "caf\xC3\xA9", image("rgb.png")) == AG4_OK);   // U+00E9 fits
    }
    Options utf16({{AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_UTF16}});
    Handle h;
    REQUIRE(open(h, d.path, &utf16.call) == AG4_OK);
    REQUIRE(add(h, tag_of_type(h, AG4_TAG_ID3V2_4), 3, "\xE2\x82\xAC", image("rgb.png")) == AG4_OK);
    Options latin1({{AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_LATIN1}});
    CHECK(save(h, nullptr, &latin1.call) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(d.contents() == original);
    CHECK(saved(save(h)));
    const std::vector<Pic> p = pictures_of(d.path);
    REQUIRE(p.size() == 1);
    CHECK(p[0].description == "\xE2\x82\xAC");
}

// ---- 11: N7

namespace {

// The value of a field in the ID3v2.3 tag of the handle.
std::string v2_field(const Handle& h, int32_t f) {
    int32_t needed = 0;
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    REQUIRE(ag4_get_tag_field(h.file, tag, f, nullptr, 0, &needed, nullptr) != AG4_INVALID_ARGUMENT);
    std::string out(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_tag_field(h.file, tag, f, out.data(), needed, &needed, nullptr) == AG4_OK);
    while (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

}  // namespace

// N7 ended for MPEG audio in step 6b (plan 2026-11-14, the one allowed edit of a field test): general fields and pictures go into one set.
TEST_CASE("pictures: N7 ended: general fields and pictures mix in one set of changes; both are written, and discard clears both", "[tag-edit][picture]") {
    const Bytes original = cat({id3v2(3, {apic_frame(3, "image/png", 3, "a", image("rgb.png"))}), audio()});
    SECTION("a field, a picture added, a field") {
        Disk d(original);
        {
            Handle h;
            REQUIRE(open(h, d.path) == AG4_OK);
            REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "x", nullptr) == AG4_OK);
            REQUIRE(add(h, tag_of_type(h, AG4_TAG_ID3V2_3), 4, "b", image("rgb.png")) == AG4_OK);
            REQUIRE(ag4_set_field(h.file, AG4_FIELD_ARTIST, "y", nullptr) == AG4_OK);
            REQUIRE(saved(save(h)));
        }
        const std::vector<Pic> p = pictures_of(d.path);
        REQUIRE(p.size() == 2);
        CHECK(p[0].description == "a");
        CHECK(p[1].description == "b");
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        CHECK(v2_field(back, AG4_FIELD_TITLE) == "x");
        CHECK(v2_field(back, AG4_FIELD_ARTIST) == "y");
    }
    SECTION("a picture removed, then a field") {
        Disk d(original);
        {
            Handle h;
            REQUIRE(open(h, d.path) == AG4_OK);
            REQUIRE(remove_picture(h, pictures(h).at(0).id) == AG4_OK);
            REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "x", nullptr) == AG4_OK);
            REQUIRE(saved(save(h)));
        }
        CHECK(pictures_of(d.path).empty());
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        CHECK(v2_field(back, AG4_FIELD_TITLE) == "x");
    }
    SECTION("ag4_discard_changes clears both") {
        Disk d(original);
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(add(h, tag_of_type(h, AG4_TAG_ID3V2_3), 4, "b", image("rgb.png")) == AG4_OK);
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "x", nullptr) == AG4_OK);
        REQUIRE(ag4_discard_changes(h.file, nullptr) == AG4_OK);
        int32_t changed = 1;
        REQUIRE(ag4_has_changes(h.file, &changed) == AG4_OK);
        CHECK(changed == 0);
        REQUIRE(saved(save(h)));
        CHECK(d.contents() == original);
    }
}

TEST_CASE("pictures: a handle with custom I/O is refused", "[tag-edit][picture]") {
    wc::Mp3 memory(cat({id3v2(3, {apic_frame(3, "image/png", 3, "a", image("rgb.png"))}), audio()}));   // custom I/O
    const auto tag = static_cast<int64_t>(memory.file->model.tags.at(0).id);
    const Bytes png = image("rgb.png");
    CHECK(ag4_add_picture(memory.file, tag, 4, "b", reinterpret_cast<const uint8_t*>(png.data()), static_cast<int32_t>(png.size()), nullptr, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_remove_picture(memory.file, static_cast<int64_t>(memory.file->model.pictures.at(0).id), nullptr) == AG4_UNSUPPORTED);
}

// ---- 12: P20, an add and its removal write nothing

TEST_CASE("pictures: P20: an add and its removal, then the save: nothing is written (MPEG ID3v2 and APE, WAV, AIFF)", "[tag-edit][picture]") {
    struct Case {
        const char* name;
        Bytes file;
        const char* file_name;
        int32_t type;   // the tag of the file the picture goes into, or the type of a new one
        bool fresh;
    };
    const std::vector<Case> cases = {
        {"MPEG, ID3v2", cat({id3v2(3, {text_frame("TIT2", "t", 3)}), audio()}), "song.mp3", AG4_TAG_ID3V2_3, false},
        {"MPEG, APE", cat({audio(), ape_tag(2000, {ape_item("Title", text_of("t"))})}), "song.mp3", AG4_TAG_APE2, false},
        {"MPEG, new ID3v2", audio(), "song.mp3", AG4_TAG_ID3V2_4, true},
        {"MPEG, new APE", audio(), "song.mp3", AG4_TAG_APE2, true},
        {"WAV", wav_of({rb::id3(id3v2(3, {text_frame("TIT2", "t", 3)}, 16))}), "song.wav", AG4_TAG_ID3V2_IN_CONTAINER, false},
        {"WAV, new chunk", wav_of({}), "song.wav", AG4_TAG_ID3V2_3, true},
        {"AIFF", aiff_of({rb::id3(id3v2(4, {text_frame("TIT2", "t", 4)}, 16), true)}), "song.aiff", AG4_TAG_ID3V2_IN_CONTAINER, false},
        {"AIFF, new chunk", aiff_of({}), "song.aiff", AG4_TAG_ID3V2_4, true},
    };
    for (const Case& c : cases) {
        INFO(c.name);
        Disk d(c.file, c.file_name);
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = c.fresh ? new_tag(h, c.type) : tag_of_type(h, c.type);
        REQUIRE(tag != 0);
        int64_t id = 0;
        REQUIRE(add(h, tag, 3, "", image("rgb.png"), &id) == AG4_OK);
        REQUIRE(remove_picture(h, id) == AG4_OK);
        ag4_save_report r = fresh_report();
        const ag4_status st = save(h, &r);
        CHECK(st == AG4_OK);
        CHECK(r.strategy == AG4_SAVE_NONE);
        CHECK(d.contents() == c.file);
    }
}

TEST_CASE("pictures: P20 FLAC: an add and its removal leave a tombstone in the run's changes (the save comes with the planner of Task 4)", "[tag-edit][picture]") {
    Disk d(flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), picture_block(3, "a", "rgb.png"), fbl::padding(100)}), "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t run = tag_of_type(h, AG4_TAG_FLAC_PICTURES);
    int64_t id = 0;
    REQUIRE(add(h, run, 4, "", image("rgb.png"), &id) == AG4_OK);
    REQUIRE(remove_picture(h, id) == AG4_OK);
    const ag4::TagEdit* e = h.file->tag_edits.find(static_cast<uint64_t>(run));
    REQUIRE(e != nullptr);
    REQUIRE(e->changes.size() == 1);
    CHECK(std::get<ag4::ItemChange>(e->changes[0]).withdrawn);
    CHECK(ag4::pictures_after_changes(*h.file) == 1);
}

// ---- 13: P18, the internal guards are not reachable through the C API

TEST_CASE("pictures: P18: the sequences that try to reach an internal guard get a refusal at the call, and no save returns AG4_INTERNAL", "[tag-edit][picture]") {
    const auto no_internal = [](Handle& h) {
        const ag4_status st = save(h);
        CHECK(st != AG4_INTERNAL);
        return st;
    };
    SECTION("MPEG: APE v1 and ID3v1 refuse the add, the save writes nothing") {
        Disk d(cat({audio(), ape_tag(1000, {ape_item("Title", text_of("t"))}), wc::id3v1_tag()}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        CHECK(add(h, tag_of_type(h, AG4_TAG_APE1), 3, "", image("rgb.png")) == AG4_UNSUPPORTED);
        CHECK(add(h, tag_of_type(h, AG4_TAG_ID3V1), 3, "", image("rgb.png")) == AG4_UNSUPPORTED);
        CHECK(add(h, new_tag(h, AG4_TAG_ID3V2_3), 3, "", Bytes(64, std::byte{0x42})) == AG4_OK);   // of no known format
        CHECK(no_internal(h) == AG4_OK);
    }
    SECTION("APE: the cover key against every live item, also after removals and text items by key") {
        Disk d(cat({audio(), ape_tag(2000, {ape_item("Cover Art (Front)", cover_value("f.png", image("rgb.png")), 2), ape_item("Title", text_of("t"))})}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_APE2);
        const int64_t front = pictures(h).at(0).id;
        CHECK(add(h, tag, 3, "", image("rgb.png")) == AG4_ALREADY_EXISTS);
        REQUIRE(remove_picture(h, front) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, tag, "COVER ART (FRONT)", nullptr, nullptr, "t", nullptr, nullptr) == AG4_OK);   // a text by key, after the removal
        CHECK(add(h, tag, 3, "", image("rgb.png")) == AG4_ALREADY_EXISTS);
        REQUIRE(add(h, tag, 4, "", image("rgb.png")) == AG4_OK);
        REQUIRE(ag4_remove_tag_field(h.file, tag, AG4_FIELD_TITLE, nullptr) == AG4_OK);
        CHECK(saved(no_internal(h)));
    }
    SECTION("ID3v2: a set by key of APIC and a field removal around an add") {
        Disk d(cat({id3v2(4, {apic_frame(4, "image/png", 3, "", image("rgb.png")), text_frame("TIT2", "t", 4)}), audio()}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_4);
        REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TRACK, "3", nullptr) == AG4_OK);
        int64_t added = 0;
        REQUIRE(add(h, tag, 4, "b", image("grey.png"), &added) == AG4_OK);
        REQUIRE(ag4_remove_tag_field(h.file, tag, AG4_FIELD_TITLE, nullptr) == AG4_OK);
        CHECK(ag4_set_item_text(h.file, tag, "APIC", nullptr, nullptr, "x", nullptr, nullptr) == AG4_UNSUPPORTED);
        REQUIRE(ag4_remove_item(h.file, added, nullptr) == AG4_OK);
        REQUIRE(add(h, tag, 4, "b", image("grey.png")) == AG4_OK);
        CHECK(saved(no_internal(h)));
        CHECK(pictures_of(d.path).size() == 2);
    }
    SECTION("WAV: the ID3v1 tag and the INFO list refuse, the tag in front and the chunk take the add") {
        Disk d(cat({wav_of({rb::list("INFO", {rb::zstr("INAM", "x")})}, id3v2(3, {text_frame("TIT2", "Front", 3)})), wc::id3v1_tag()}), "song.wav");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        CHECK(add(h, tag_of_type(h, AG4_TAG_ID3V2_3), 3, "", image("rgb.png")) == AG4_OK);
        CHECK(add(h, tag_of_type(h, AG4_TAG_ID3V1), 3, "", image("rgb.png")) == AG4_UNSUPPORTED);
        CHECK(add(h, tag_of_type(h, AG4_TAG_RIFF_INFO), 3, "", image("rgb.png")) == AG4_UNSUPPORTED);
        REQUIRE(add(h, new_tag(h, AG4_TAG_ID3V2_IN_CONTAINER), 3, "", image("rgb.png")) == AG4_OK);
        CHECK(saved(no_internal(h)));
        CHECK(pictures_of(d.path).size() == 2);
    }
    SECTION("FLAC: a second run, beside a run that stays, is refused at ag4_add_tag") {
        Disk d(flac_of({picture_block(3, "a", "rgb.png"), fbl::padding(10)}), "song.flac");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        int64_t id = 0;
        CHECK(ag4_add_tag(h.file, AG4_TAG_FLAC_PICTURES, &id, nullptr) == AG4_UNSUPPORTED);
        CHECK(add(h, tag_of_type(h, AG4_TAG_VORBIS_COMMENT), 3, "", image("rgb.png")) == AG4_NOT_FOUND);   // no comment: no tag ID 0
        CHECK(no_internal(h) == AG4_OK);   // nothing held
    }
}

// ---- 14: COVERART and COVERARTMIME (the caller decides, B1)

namespace {

const std::string kMimeStays = "info\tthe field COVERARTMIME of the same rank as the removed COVERART stays: readers pair the two by their rank, so that a later COVERART may "
                               "be read with another media type";

std::string base64_field(const std::string& name, const Bytes& data) { return name + "=" + fbl::base64(data); }

std::vector<std::string> item_keys(const Handle& h, int64_t tag) {
    std::vector<std::string> out;
    for (const int64_t item : item_ids(h, tag)) out.push_back(item_key(h, item));
    return out;
}

}  // namespace

TEST_CASE("pictures: the removal of a COVERART field removes that field alone, and an info says that the COVERARTMIME of its rank stays", "[tag-edit][picture]") {
    const std::vector<std::string> fields = {"TITLE=x", base64_field("COVERART", image("rgb.png")), "COVERARTMIME=image/png", base64_field("COVERART", image("baseline.jpg")),
                                             "COVERARTMIME=image/jpeg"};
    for (const bool by_picture : {true, false}) {
        INFO(std::string(by_picture ? "ag4_remove_picture" : "ag4_remove_item"));
        Disk d(flac_of({fbl::vorbis_comment("ref", fields), fbl::padding(100)}), "song.flac");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const std::vector<Pic> before = pictures(h);
        REQUIRE(before.size() == 2);
        if (by_picture) REQUIRE(remove_picture(h, before[0].id) == AG4_OK);
        else REQUIRE(ag4_remove_item(h.file, before[0].item, nullptr) == AG4_OK);
        REQUIRE(saved(save(h)));
        CHECK(save_messages(h).find(kMimeStays) != std::string::npos);
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        CHECK(item_keys(back, tag_of_type(back, AG4_TAG_VORBIS_COMMENT)) == std::vector<std::string>{"", "TITLE", "COVERARTMIME", "COVERART", "COVERARTMIME"});
        const std::vector<Pic> after = pictures(back);
        REQUIRE(after.size() == 1);
        CHECK(after[0].mime == "image/png");   // the rank decides for a reader: what the info says
        CHECK(after[0].data == image("baseline.jpg"));
    }
}

TEST_CASE("pictures: a caller who removes the COVERARTMIME with its COVERART, in either order, gets no info; nor does a COVERART without one", "[tag-edit][picture]") {
    const std::vector<std::string> fields = {base64_field("COVERART", image("rgb.png")), base64_field("COVERART", image("baseline.jpg")), "COVERARTMIME=image/png"};
    for (const bool mime_first : {true, false}) {
        INFO("the COVERARTMIME first: " << mime_first);
        Disk d(flac_of({fbl::vorbis_comment("ref", fields), fbl::padding(100)}), "song.flac");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const std::vector<Pic> before = pictures(h);
        REQUIRE(before.size() == 2);
        const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
        const int64_t mime = item_ids(h, tag).at(3);
        REQUIRE(item_key(h, mime) == "COVERARTMIME");
        if (mime_first) REQUIRE(ag4_remove_item(h.file, mime, nullptr) == AG4_OK);
        REQUIRE(remove_picture(h, before[0].id) == AG4_OK);
        if (!mime_first) REQUIRE(ag4_remove_item(h.file, mime, nullptr) == AG4_OK);
        REQUIRE(saved(save(h)));
        CHECK(save_messages(h).find("COVERARTMIME") == std::string::npos);
        REQUIRE(pictures_of(d.path).size() == 1);
    }
    Disk d(flac_of({fbl::vorbis_comment("ref", fields), fbl::padding(100)}), "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const std::vector<Pic> before = pictures(h);
    REQUIRE(remove_picture(h, before[1].id) == AG4_OK);   // rank 1 has no COVERARTMIME
    REQUIRE(saved(save(h)));
    CHECK(save_messages(h).find("COVERARTMIME") == std::string::npos);
    const std::vector<Pic> after = pictures_of(d.path);
    REQUIRE(after.size() == 1);
    CHECK(after[0].mime == "image/png");
    CHECK(after[0].data == image("rgb.png"));
}

TEST_CASE("pictures: a METADATA_BLOCK_PICTURE set as text is listed as a picture with its bytes, another value reads back as text", "[tag-edit][picture]") {
    const Bytes png = image("rgb.png");
    const std::string block = fbl::base64(fbl::picture(3, "image/png", "front", 70, 3, 24, 0, png).payload);
    Disk d(flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), fbl::padding(100)}), "song.flac");
    {
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
        REQUIRE(ag4_set_item_text(h.file, tag, "METADATA_BLOCK_PICTURE", nullptr, nullptr, block.c_str(), nullptr, nullptr) == AG4_OK);
        REQUIRE(ag4_set_item_text(h.file, tag, "COVERART", nullptr, nullptr, "abc", nullptr, nullptr) == AG4_OK);
        REQUIRE(saved(save(h)));
    }
    Handle back;
    REQUIRE(open(back, d.path) == AG4_OK);
    const std::vector<Pic> after = pictures(back);
    REQUIRE(after.size() == 1);
    CHECK(after[0].type == 3);
    CHECK(after[0].mime == "image/png");
    CHECK(after[0].description == "front");
    CHECK(after[0].data == png);
    const int64_t comment = tag_of_type(back, AG4_TAG_VORBIS_COMMENT);
    const int64_t cover = item_ids(back, comment).at(3);
    REQUIRE(item_key(back, cover) == "COVERART");
    ag4_item_info info{};
    info.struct_size = sizeof info;
    REQUIRE(ag4_get_item_info(back.file, cover, &info, nullptr) == AG4_OK);
    CHECK(info.kind == AG4_ITEM_TEXT);
}

// ---- the FLAC saves of Task 4b (P12, P13, P20): the sequences that reached AG4_INTERNAL of the planner in Task 3 save now.  Each saved chain is parsed by the
// test's own walk and each new PICTURE block compared with the block of the test builder (RFC 9639 8.8, checked against ffprobe and libFLAC), then read
// back by a second ag4_open.

namespace {

// The blocks of a saved FLAC file: (type, payload).
std::vector<std::pair<int, Bytes>> flac_blocks(const Bytes& file) {
    std::vector<std::pair<int, Bytes>> out;
    const flacwrite::Chain c = flacwrite::parse_chain(file);
    for (const flacwrite::ChainBlock& b : c.blocks) {
        const auto from = file.begin() + static_cast<std::ptrdiff_t>(b.offset + 4);
        out.emplace_back(b.type, Bytes(from, from + static_cast<std::ptrdiff_t>(b.length)));
    }
    return out;
}

std::vector<int> flac_types(const Bytes& file) {
    std::vector<int> out;
    for (const auto& [type, payload] : flac_blocks(file)) out.push_back(type);
    return out;
}

// The payloads of the PICTURE blocks in chain order.
std::vector<Bytes> flac_pictures(const Bytes& file) {
    std::vector<Bytes> out;
    for (const auto& [type, payload] : flac_blocks(file))
        if (type == 6) out.push_back(payload);
    return out;
}

Bytes frames_of(const Bytes& file) {
    const flacwrite::Chain c = flacwrite::parse_chain(file);
    return Bytes(file.begin() + static_cast<std::ptrdiff_t>(c.audio_start), file.end());
}

Bytes comment_payload(const Bytes& file) {
    for (const auto& [type, payload] : flac_blocks(file))
        if (type == 4) return payload;
    return {};
}

}  // namespace

TEST_CASE("pictures: FLAC: an add into a run of the file saves; the new block is the builder's, every other block and the frames stay", "[tag-edit][picture]") {
    const Bytes original = flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), picture_block(3, "front", "rgb.png"), fbl::padding(4000)});
    Disk d(original, "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(add(h, tag_of_type(h, AG4_TAG_FLAC_PICTURES), AG4_PICTURE_BACK_COVER, "back", image("baseline.jpg")) == AG4_OK);
    ag4_save_report r = fresh_report();
    REQUIRE(saved(save(h, &r)));
    CHECK(r.strategy == AG4_SAVE_IN_PLACE);   // the PADDING behind the run holds it
    const Bytes after = d.contents();
    CHECK(after.size() == original.size());
    CHECK(flac_types(after) == std::vector<int>{0, 4, 6, 6, 1});
    CHECK(flac_pictures(after) == std::vector<Bytes>{picture_block(3, "front", "rgb.png").payload, picture_block(4, "back", "baseline.jpg").payload});
    CHECK(comment_payload(after) == comment_payload(original));
    CHECK(frames_of(after) == frames_of(original));
    const std::vector<Pic> p = pictures_of(d.path);
    REQUIRE(p.size() == 2);
    check_picture(p[0], 3, "front", "rgb.png");
    check_picture(p[1], AG4_PICTURE_BACK_COVER, "back", "baseline.jpg");
    Handle back;
    REQUIRE(open(back, d.path) == AG4_OK);
    CHECK(tags_of_type(back, AG4_TAG_FLAC_PICTURES).size() == 1);
}

TEST_CASE("pictures: FLAC: ag4_add_tag(AG4_TAG_FLAC_PICTURES) and two adds make one run behind the comment (P13 b)", "[tag-edit][picture]") {
    const Bytes original = flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), fbl::padding(4000)});
    Disk d(original, "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t run = new_tag(h, AG4_TAG_FLAC_PICTURES);
    REQUIRE(add(h, run, AG4_PICTURE_FRONT_COVER, "", image("rgb.png")) == AG4_OK);
    REQUIRE(add(h, run, AG4_PICTURE_FRONT_COVER, "", image("grey.png")) == AG4_OK);   // no uniqueness in FLAC (P8)
    REQUIRE(saved(save(h)));
    const Bytes after = d.contents();
    CHECK(flac_types(after) == std::vector<int>{0, 4, 6, 6, 1});
    CHECK(flac_pictures(after) == std::vector<Bytes>{picture_block(3, "", "rgb.png").payload, picture_block(3, "", "grey.png").payload});
    CHECK(comment_payload(after) == comment_payload(original));
    CHECK(frames_of(after) == frames_of(original));
    const std::vector<Pic> p = pictures_of(d.path);
    REQUIRE(p.size() == 2);
    check_picture(p[0], 3, "", "rgb.png");
    check_picture(p[1], 3, "", "grey.png");
}

TEST_CASE("pictures: FLAC: a new run in a file without a comment goes behind STREAMINFO (P13 c), with a new comment in its window", "[tag-edit][picture]") {
    for (const bool comment : {false, true}) {
        INFO(comment);
        const Bytes original = flac_of({fbl::padding(10)});
        Disk d(original, "song.flac");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        if (comment) REQUIRE(ag4_set_tag_field(h.file, new_tag(h, AG4_TAG_VORBIS_COMMENT), AG4_FIELD_TITLE, "t", nullptr) == AG4_OK);
        REQUIRE(add(h, new_tag(h, AG4_TAG_FLAC_PICTURES), AG4_PICTURE_MEDIA, "m", image("palette.png")) == AG4_OK);
        REQUIRE(saved(save(h)));
        const Bytes after = d.contents();
        CHECK(flac_types(after) == (comment ? std::vector<int>{0, 4, 6, 1} : std::vector<int>{0, 6, 1}));   // the window over the old PADDING, rebuilt with PaddingFlac
        CHECK(flac_pictures(after) == std::vector<Bytes>{picture_block(AG4_PICTURE_MEDIA, "m", "palette.png").payload});
        CHECK(frames_of(after) == frames_of(original));
        const std::vector<Pic> p = pictures_of(d.path);
        REQUIRE(p.size() == 1);
        check_picture(p[0], AG4_PICTURE_MEDIA, "m", "palette.png");
    }
}

TEST_CASE("pictures: FLAC: every run removed and a new run takes the place of the first (P13 a)", "[tag-edit][picture]") {
    const Bytes original = flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), picture_block(3, "a", "rgb.png"), fbl::padding(3000), fbl::application("abcd", Bytes(8)),
                                    picture_block(4, "b", "grey.png")});
    Disk d(original, "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    for (const int64_t run : tags_of_type(h, AG4_TAG_FLAC_PICTURES)) REQUIRE(ag4_remove_tag(h.file, run, nullptr) == AG4_OK);
    REQUIRE(add(h, new_tag(h, AG4_TAG_FLAC_PICTURES), AG4_PICTURE_LEAFLET, "new", image("baseline.jpg")) == AG4_OK);
    REQUIRE(saved(save(h)));
    const Bytes after = d.contents();
    CHECK(flac_types(after) == std::vector<int>{0, 4, 6, 1, 2, 1});   // the run in A's window with its PADDING, B's block as room
    CHECK(flac_pictures(after) == std::vector<Bytes>{picture_block(AG4_PICTURE_LEAFLET, "new", "baseline.jpg").payload});
    CHECK(after.size() == original.size());
    CHECK(frames_of(after) == frames_of(original));
    const std::vector<Pic> p = pictures_of(d.path);
    REQUIRE(p.size() == 1);
    check_picture(p[0], AG4_PICTURE_LEAFLET, "new", "baseline.jpg");
}

TEST_CASE("pictures: FLAC: a block removed from the middle of a run is a rebuild and the run stays one run; InPlaceOnly refuses it (P12)", "[tag-edit][picture]") {
    const Bytes original = flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), picture_block(3, "a", "rgb.png"), picture_block(4, "b", "grey.png"),
                                    picture_block(5, "c", "palette.png"), fbl::padding(100)});
    Disk d(original, "song.flac");
    {
        Options only({{AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY}});
        Handle h;
        REQUIRE(open(h, d.path, &only.call) == AG4_OK);
        REQUIRE(remove_picture(h, pictures(h).at(1).id) == AG4_OK);
        std::string m;
        CHECK(save(h, nullptr, nullptr, &m) == AG4_UNSUPPORTED);
        CHECK(m.find("cannot be written in place") != std::string::npos);
        CHECK(d.contents() == original);
    }
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(remove_picture(h, pictures(h).at(1).id) == AG4_OK);
    ag4_save_report r = fresh_report();
    REQUIRE(saved(save(h, &r)));
    CHECK(r.strategy == AG4_SAVE_REBUILD);
    const Bytes after = d.contents();
    CHECK(flac_types(after) == std::vector<int>{0, 4, 6, 6, 1});
    CHECK(flac_pictures(after) == std::vector<Bytes>{picture_block(3, "a", "rgb.png").payload, picture_block(5, "c", "palette.png").payload});
    CHECK(frames_of(after) == frames_of(original));
    Handle back;
    REQUIRE(open(back, d.path) == AG4_OK);
    CHECK(tags_of_type(back, AG4_TAG_FLAC_PICTURES).size() == 1);
    const std::vector<Pic> p = pictures(back);
    REQUIRE(p.size() == 2);
    check_picture(p[0], 3, "a", "rgb.png");
    check_picture(p[1], 5, "c", "palette.png");
}

TEST_CASE("pictures: FLAC: the last block of a run removed removes the run, with an info; a replace puts the new picture at the end of the run (P12, P19)", "[tag-edit][picture]") {
    const Bytes original = flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), picture_block(3, "a", "rgb.png"), picture_block(4, "b", "grey.png"), fbl::padding(5000)});
    {
        Disk d(original, "song.flac");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        for (const Pic& p : pictures(h)) REQUIRE(remove_picture(h, p.id) == AG4_OK);
        REQUIRE(saved(save(h)));
        CHECK(save_messages(h).find("info\tthe run of PICTURE blocks holds no block after the changes: it was removed") != std::string::npos);
        CHECK(flac_types(d.contents()) == std::vector<int>{0, 4, 1});
        CHECK(d.contents().size() == original.size());
        CHECK(pictures_of(d.path).empty());
    }
    Disk d(original, "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(remove_picture(h, pictures(h).at(0).id) == AG4_OK);
    REQUIRE(add(h, tag_of_type(h, AG4_TAG_FLAC_PICTURES), 3, "a", image("baseline.jpg")) == AG4_OK);
    REQUIRE(saved(save(h)));
    CHECK(flac_pictures(d.contents()) == std::vector<Bytes>{picture_block(4, "b", "grey.png").payload, picture_block(3, "a", "baseline.jpg").payload});
    CHECK(frames_of(d.contents()) == frames_of(original));
}

TEST_CASE("pictures: FLAC: an add and its removal, or a new run without a picture, write nothing (P20, N2)", "[tag-edit][picture]") {
    const Bytes original = flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), picture_block(3, "a", "rgb.png"), fbl::padding(100)});
    const Bytes without_run = flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), fbl::padding(100)});
    for (int k = 0; k < 4; ++k) {
        INFO(k);
        Disk d(k == 0 ? original : without_run, "song.flac");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        if (k == 0) {   // into the run of the file
            int64_t id = 0;
            REQUIRE(add(h, tag_of_type(h, AG4_TAG_FLAC_PICTURES), 4, "", image("rgb.png"), &id) == AG4_OK);
            REQUIRE(remove_picture(h, id) == AG4_OK);
        } else {   // a new run: alone (1), with an add removed by ag4_remove_picture (2) and by ag4_remove_item (3)
            const int64_t run = new_tag(h, AG4_TAG_FLAC_PICTURES);
            int64_t id = 0;
            if (k >= 2) REQUIRE(add(h, run, 4, "", image("rgb.png"), &id) == AG4_OK);
            if (k == 2) REQUIRE(remove_picture(h, id) == AG4_OK);
            if (k == 3) REQUIRE(ag4_remove_item(h.file, id, nullptr) == AG4_OK);
        }
        ag4_save_report r = fresh_report();
        CHECK(save(h, &r) == AG4_OK);
        CHECK(r.strategy == AG4_SAVE_NONE);
        CHECK(d.contents() == (k == 0 ? original : without_run));
        CHECK(h.file->tag_edits.held_picture_bytes() == 0);
    }
}

TEST_CASE("pictures: a picture that takes an ID3v2 tag above MaxTagSize is refused at the save, the file unchanged (P7, P16)", "[tag-edit][picture]") {
    const Bytes original = cat({id3v2(3, {text_frame("TIT2", "t", 3)}), audio()});
    Disk d(original);
    Options small({{AG4_OPT_MAX_TAG_SIZE, 4096}});
    Handle h;
    REQUIRE(open(h, d.path, &small.call) == AG4_OK);
    REQUIRE(add(h, tag_of_type(h, AG4_TAG_ID3V2_3), 3, "", big_png(5000)) == AG4_OK);   // MaxPictureSize is the limit of the call
    std::string m;
    CHECK(save(h, nullptr, nullptr, &m) == AG4_LIMIT_EXCEEDED);
    CHECK(m.find("above max_tag_size 4096") != std::string::npos);
    CHECK(d.contents() == original);
}

// ---- pictures of any format (A5 of docs/formats/tag-level-writing.md; plan 2026-12-24-caller-decides-a5-a9.md, R1 and R2)

namespace {

// The numbers of ag4_add_picture_as; -1: from the bytes.
struct Named {
    const char* mime = nullptr;
    int32_t width = -1, height = -1, depth = -1, colors = -1;
};

ag4_status add_as(Handle& h, int64_t tag, int32_t type, const Named& n, const char* description, const Bytes& data, int64_t* id = nullptr, std::string* message = nullptr) {
    ag4_error* e = nullptr;
    const ag4_status s = ag4_add_picture_as(h.file, tag, type, n.mime, description, n.width, n.height, n.depth, n.colors, reinterpret_cast<const uint8_t*>(data.data()),
                                            static_cast<int32_t>(data.size()), id, &e);
    const std::string m = message_of(e);
    if (message) *message = m;
    return s;
}

// The start of a JPEG XL codestream (ISO/IEC 18181-1: 0xFF 0x0A), a format image_info does not know.
Bytes jxl() {
    Bytes b(100, std::byte{0x5A});
    b[0] = std::byte{0xFF};
    b[1] = std::byte{0x0A};
    return b;
}

constexpr const char* kNotRecognised = "the format of the picture was not recognised";

bool holds(const Bytes& where, const Bytes& what) { return std::search(where.begin(), where.end(), what.begin(), what.end()) != where.end(); }

}  // namespace

TEST_CASE("pictures: any format: an ID3v2 tag takes bytes AG4 does not know, with the implied media type image/ and an info (A5)", "[tag-edit][picture][any-format]") {
    const int kind = GENERATE(0, 1, 2);   // MPEG audio, WAV, AIFF
    const Bytes original = kind == 0 ? audio() : kind == 1 ? wav_of({}) : aiff_of({});
    Disk d(original, kind == 0 ? "song.mp3" : kind == 1 ? "song.wav" : "song.aiff");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(add(h, new_tag(h, AG4_TAG_ID3V2_3), 3, "x", jxl()) == AG4_OK);
    CHECK(save(h) == AG4_OK);
    CHECK(save_messages(h).find(std::string("info\t") + kNotRecognised) != std::string::npos);
    CHECK(save_messages(h).find("warning") == std::string::npos);
    const std::vector<Pic> p = pictures_of(d.path);
    REQUIRE(p.size() == 1);
    CHECK(p[0].mime == "image/");
    CHECK(p[0].data == jxl());
    CHECK(p[0].format == AG4_IMAGE_UNKNOWN);
    CHECK(holds(d.contents(), cat({text_of("image/"), Bytes(1), Bytes(1, std::byte{3})})));   // ID3v2.3.0 4.15: the media type, a NUL, the type
}

TEST_CASE("pictures: any format: a PICTURE block has the numbers 0 where they are not known (RFC 9639 8.8), also for a known format without a size", "[tag-edit][picture][any-format]") {
    Disk d(flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), fbl::padding(4000)}), "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t run = new_tag(h, AG4_TAG_FLAC_PICTURES);
    REQUIRE(add(h, run, 3, "u", jxl()) == AG4_OK);
    REQUIRE(add(h, run, 4, "s", jpeg_without_size()) == AG4_OK);
    CHECK(save(h) == AG4_OK);
    CHECK(save_messages(h).find(kNotRecognised) != std::string::npos);
    CHECK(flac_pictures(d.contents()) == std::vector<Bytes>{fbl::picture(3, "application/octet-stream", "u", 0, 0, 0, 0, jxl()).payload,
                                                            fbl::picture(4, "image/jpeg", "s", 0, 0, 0, 0, jpeg_without_size()).payload});
}

TEST_CASE("pictures: any format: an APE cover without a description and of an unknown format is named cover", "[tag-edit][picture][any-format]") {
    Disk d(audio());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(add(h, new_tag(h, AG4_TAG_APE2), 3, "", jxl()) == AG4_OK);
    CHECK(save(h) == AG4_OK);
    CHECK(save_messages(h).find(kNotRecognised) != std::string::npos);
    CHECK(holds(d.contents(), pictest::ape_cover_item(3, "cover", jxl())));
    const std::vector<Pic> p = pictures_of(d.path);
    REQUIRE(p.size() == 1);
    CHECK(p[0].description == "cover");
    CHECK(p[0].data == jxl());
}

TEST_CASE("pictures: the caller names the media type and the numbers; what the tag has no place for is left out with an info", "[tag-edit][picture][any-format]") {
    const Named named{"image/jxl", 640, 480, 24, 7};
    SECTION("FLAC holds all of them") {
        Disk d(flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), fbl::padding(4000)}), "song.flac");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(add_as(h, new_tag(h, AG4_TAG_FLAC_PICTURES), 3, named, "front", jxl()) == AG4_OK);
        CHECK(save(h) == AG4_OK);
        CHECK(save_messages(h).empty());   // the caller named the format: nothing to tell
        CHECK(flac_pictures(d.contents()) == std::vector<Bytes>{fbl::picture(3, "image/jxl", "front", 640, 480, 24, 7, jxl()).payload});
    }
    SECTION("ID3v2 holds the media type") {
        Disk d(audio());
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(add_as(h, new_tag(h, AG4_TAG_ID3V2_4), 3, named, "front", jxl()) == AG4_OK);
        CHECK(save(h) == AG4_OK);
        CHECK(save_messages(h).find("info\tan ID3v2 tag has no place for the size, the depth and the colours of a picture") != std::string::npos);
        CHECK(save_messages(h).find(kNotRecognised) == std::string::npos);
        const std::vector<Pic> p = pictures_of(d.path);
        REQUIRE(p.size() == 1);
        CHECK(p[0].mime == "image/jxl");
        CHECK(p[0].data == jxl());
    }
    SECTION("APE holds none") {
        Disk d(audio());
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(add_as(h, new_tag(h, AG4_TAG_APE2), 3, named, "a.jxl", jxl()) == AG4_OK);
        CHECK(save(h) == AG4_OK);
        CHECK(save_messages(h).find("info\tan APE tag has no place for the media type, the size, the depth and the colours of a picture") != std::string::npos);
        CHECK(holds(d.contents(), pictest::ape_cover_item(3, "a.jxl", jxl())));
    }
}

TEST_CASE("pictures: the media type of the caller is written as given, also against the bytes; -1 and NULL take the bytes", "[tag-edit][picture][any-format]") {
    Disk d(flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), fbl::padding(4000)}), "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t run = new_tag(h, AG4_TAG_FLAC_PICTURES);
    const Bytes png = image("rgb.png");
    const ImageCase c = image_case("rgb.png");
    const auto u = [](int32_t v) { return static_cast<uint32_t>(v); };
    REQUIRE(add_as(h, run, 3, Named{"image/jpeg", -1, 5, -1, -1}, "a", png) == AG4_OK);
    REQUIRE(add_as(h, run, 4, Named{}, "b", png) == AG4_OK);
    REQUIRE(add_as(h, run, 5, Named{"", 0, 0, 0, 0}, "c", png) == AG4_OK);
    CHECK(save(h) == AG4_OK);
    CHECK(flac_pictures(d.contents()) == std::vector<Bytes>{fbl::picture(3, "image/jpeg", "a", u(c.width), 5, u(c.depth), 0, png).payload,
                                                            fbl::picture(4, "image/png", "b", u(c.width), u(c.height), u(c.depth), 0, png).payload,
                                                            fbl::picture(5, "", "c", 0, 0, 0, 0, png).payload});
}

TEST_CASE("pictures: the media type --> makes a linked picture in an ID3v2 tag and in a PICTURE block; an APE cover item has no form for it", "[tag-edit][picture][any-format]") {
    const Bytes uri = text_of("cover.jpg");
    for (const bool flac : {false, true}) {
        CAPTURE(flac);
        Disk d(flac ? flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), fbl::padding(4000)}) : audio(), flac ? "song.flac" : "song.mp3");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(add_as(h, new_tag(h, flac ? AG4_TAG_FLAC_PICTURES : AG4_TAG_ID3V2_4), 3, Named{"-->"}, "x", uri) == AG4_OK);
        CHECK(save(h) == AG4_OK);
        CHECK(save_messages(h).empty());
        if (flac) CHECK(flac_pictures(d.contents()) == std::vector<Bytes>{fbl::picture(3, "-->", "x", 0, 0, 0, 0, uri).payload});
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        int64_t id = 0;
        int32_t n = 0;
        REQUIRE(ag4_list_pictures(back.file, &id, 1, &n, nullptr) == AG4_OK);
        REQUIRE(n == 1);
        ag4_picture_info info{};
        info.struct_size = sizeof info;
        REQUIRE(ag4_get_picture_info(back.file, id, &info, nullptr) == AG4_OK);
        CHECK(info.image_format == AG4_IMAGE_LINK);
        CHECK(picture_string(back, id, AG4_PICTURE_TEXT_LINK) == "cover.jpg");
    }
    Disk d(audio());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    std::string m;
    CHECK(add_as(h, new_tag(h, AG4_TAG_APE2), 3, Named{"-->"}, "x", uri, nullptr, &m) == AG4_UNSUPPORTED);
    CHECK(m == "an APE cover item holds an image, never a link to one");
}

TEST_CASE("pictures: ag4_add_picture_as: what is refused", "[tag-edit][picture][any-format]") {
    Disk d(flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), fbl::padding(4000)}), "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t run = new_tag(h, AG4_TAG_FLAC_PICTURES);
    int64_t id = -7;
    for (const char* mime : {"image/\x1F", "image/\x7F", "image/\xC3\xA9"}) CHECK(add_as(h, run, 3, Named{mime}, "", jxl(), &id) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(add_as(h, run, 3, Named{nullptr, -2, -1, -1, -1}, "", jxl(), &id) == AG4_INVALID_ARGUMENT);
    CHECK(add_as(h, run, 3, Named{nullptr, -1, -2, -1, -1}, "", jxl(), &id) == AG4_INVALID_ARGUMENT);
    CHECK(add_as(h, run, 3, Named{nullptr, -1, -1, -2, -1}, "", jxl(), &id) == AG4_INVALID_ARGUMENT);
    CHECK(add_as(h, run, 3, Named{nullptr, -1, -1, -1, -2}, "", jxl(), &id) == AG4_INVALID_ARGUMENT);
    CHECK(add_as(h, run, 3, Named{std::string(300, 'm').c_str()}, "", Bytes(0xFFFFFF - 32 - 299, std::byte{1}), &id) == AG4_VALUE_TOO_LARGE);
    CHECK(id == -7);
    // an unknown picture added and removed again leaves no hint behind
    REQUIRE(add(h, run, 3, "", jxl(), &id) == AG4_OK);
    REQUIRE(remove_picture(h, id) == AG4_OK);
    CHECK(save(h) == AG4_OK);
    CHECK(save_messages(h).find(kNotRecognised) == std::string::npos);
}

// ---- the raw bytes of picture and text frames and of APE cover items (A6; plan 2026-12-24-caller-decides-a5-a9.md, R3 and R4)

namespace {

ag4_status set_bytes(Handle& h, int64_t tag, const char* key, const Bytes& v, int64_t* id = nullptr, const char* description = nullptr) {
    return ag4_set_item_bytes(h.file, tag, key, description, reinterpret_cast<const uint8_t*>(v.data()), static_cast<int32_t>(v.size()), id, nullptr);
}

// The body of an APIC frame of the independent builder: without the 10 bytes of the frame header.
Bytes apic_body(int version, const std::string& mime, int type, const std::string& description, const Bytes& data) {
    const Bytes f = apic_frame(version, mime, type, description, data);
    return Bytes(f.begin() + 10, f.end());
}

Bytes raw(std::initializer_list<int> v) {
    Bytes b;
    for (const int x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}

std::vector<std::string> texts_of(const Handle& h, int64_t item) {
    std::vector<std::string> out;
    char buf[256];
    int32_t needed = 0;
    for (int32_t i = 0; ag4_get_item_text(h.file, item, i, buf, sizeof buf, &needed, nullptr) == AG4_OK; ++i) out.emplace_back(buf);
    return out;
}

std::vector<int64_t> items_of_key(const Handle& h, int64_t tag, const std::string& key) {
    std::vector<int64_t> out;
    for (const int64_t i : item_ids(h, tag))
        if (item_key(h, i) == key) out.push_back(i);
    return out;
}

}  // namespace

TEST_CASE("raw bytes: APIC goes by the description in its bytes: created, replaced under the same ID, another description is a further frame", "[tag-edit][picture][raw-bytes]") {
    const int version = GENERATE(3, 4);
    const bool chunk = GENERATE(false, true);
    CAPTURE(version, chunk);
    const Bytes png = image("rgb.png"), jpg = image("baseline.jpg");
    const Bytes tag_bytes = id3v2(version, {text_frame("TIT2", "Song", version)});
    rb::Chunk id3_chunk{};
    id3_chunk.id = "id3 ";
    id3_chunk.payload = tag_bytes;
    const Bytes original = chunk ? wav_of(std::vector<rb::Chunk>(1, id3_chunk)) : cat({tag_bytes, audio()});
    Disk d(original, chunk ? "song.wav" : "song.mp3");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, chunk ? AG4_TAG_ID3V2_IN_CONTAINER : version == 3 ? AG4_TAG_ID3V2_3 : AG4_TAG_ID3V2_4);
    REQUIRE(tag != 0);
    int64_t first = 0, again = 0, other = 0;
    REQUIRE(set_bytes(h, tag, "APIC", apic_body(version, "image/png", 3, "a", png), &first) == AG4_OK);
    REQUIRE(set_bytes(h, tag, "APIC", apic_body(version, "image/jpeg", 4, "a", jpg), &again) == AG4_OK);
    REQUIRE(set_bytes(h, tag, "APIC", apic_body(version, "image/png", 5, "b", png), &other) == AG4_OK);
    CHECK(first == again);
    CHECK(other != first);
    CHECK(set_bytes(h, tag, "APIC", raw({0}), &other) == AG4_INVALID_ARGUMENT);
    CHECK(set_bytes(h, tag, "APIC", apic_body(version, "image/png", 5, "b", png), &other, "c") == AG4_INVALID_ARGUMENT);   // contradicts the bytes
    REQUIRE(saved(save(h)));
    const std::vector<Pic> p = pictures_of(d.path);
    REQUIRE(p.size() == 2);
    check_picture(p[0], 4, "a", "baseline.jpg");
    check_picture(p[1], 5, "b", "rgb.png");
    CHECK(holds(d.contents(), apic_body(version, "image/jpeg", 4, "a", jpg)));
}

TEST_CASE("raw bytes: a picture frame of the file is replaced by the bytes of its description", "[tag-edit][picture][raw-bytes]") {
    Disk d(cat({id3v2(3, {apic_frame(3, "image/png", 3, "", image("rgb.png")), apic_frame(3, "image/png", 4, "b", image("rgb.png"))}), audio()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const std::vector<Pic> before = pictures(h);
    int64_t id = 0;
    REQUIRE(set_bytes(h, tag_of_type(h, AG4_TAG_ID3V2_3), "APIC", apic_body(3, "image/jpeg", 6, "b", image("baseline.jpg")), &id) == AG4_OK);
    CHECK(id == before.at(1).item);
    int64_t fresh = 0;
    REQUIRE(set_bytes(h, tag_of_type(h, AG4_TAG_ID3V2_3), "APIC", apic_body(3, "image/jpeg", 7, "new", image("baseline.jpg")), &fresh) == AG4_OK);
    CHECK(fresh != before.at(0).item);   // a frame with an empty description is found by the empty one only
    REQUIRE(saved(save(h)));
    const std::vector<Pic> p = pictures_of(d.path);
    REQUIRE(p.size() == 3);
    check_picture(p[0], 3, "", "rgb.png");
    check_picture(p[1], 6, "b", "baseline.jpg");
    check_picture(p[2], 7, "new", "baseline.jpg");
}

TEST_CASE("raw bytes: a picture set by bytes is removed by ag4_remove_picture, and ag4_add_picture sees it", "[tag-edit][picture][raw-bytes]") {
    const bool ape = GENERATE(false, true);
    const bool over_added = GENERATE(false, true);   // the bytes go over a picture ag4_add_picture added in the same set
    CAPTURE(ape, over_added);
    const Bytes png = image("rgb.png"), jpg = image("baseline.jpg");
    Disk d(audio());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = new_tag(h, ape ? AG4_TAG_APE2 : AG4_TAG_ID3V2_4);
    const char* key = ape ? "Cover Art (Front)" : "APIC";
    const Bytes body = ape ? cover_value("x", png) : apic_body(4, "image/png", 3, "x", png);
    int64_t added = 0, id = 0;
    if (over_added) REQUIRE(add(h, tag, 3, "x", jpg, &added) == AG4_OK);
    REQUIRE(set_bytes(h, tag, key, body, &id) == AG4_OK);
    if (over_added) CHECK(id == added);
    CHECK(add(h, tag, 3, "x", jpg) == AG4_ALREADY_EXISTS);
    SECTION("saved as it is") {
        REQUIRE(saved(save(h)));
        const std::vector<Pic> p = pictures_of(d.path);
        REQUIRE(p.size() == 1);
        check_picture(p[0], 3, "x", "rgb.png", ape);
    }
    SECTION("removed") {
        const bool by_picture = GENERATE(true, false);
        REQUIRE((by_picture ? remove_picture(h, id) : ag4_remove_item(h.file, id, nullptr)) == AG4_OK);
        CHECK(remove_picture(h, id) == AG4_NOT_FOUND);
        REQUIRE(ag4_set_item_text(h.file, tag, ape ? "Title" : "TIT2", nullptr, nullptr, "t", nullptr, nullptr) == AG4_OK);
        REQUIRE(saved(save(h)));
        CHECK(pictures_of(d.path).empty());
    }
    SECTION("removed and replaced") {
        REQUIRE(remove_picture(h, id) == AG4_OK);
        REQUIRE(add(h, tag, 3, "x", jpg) == AG4_OK);
        REQUIRE(saved(save(h)));
        const std::vector<Pic> p = pictures_of(d.path);
        REQUIRE(p.size() == 1);
        check_picture(p[0], 3, "x", "baseline.jpg", ape);
    }
}

TEST_CASE("raw bytes: ag4_remove_picture of an ID that names another item set by bytes is no picture", "[tag-edit][picture][raw-bytes]") {
    Disk d(audio());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t id = 0;
    REQUIRE(set_bytes(h, new_tag(h, AG4_TAG_ID3V2_4), "PRIV", raw({'o', 0, 1}), &id) == AG4_OK);
    CHECK(remove_picture(h, id) == AG4_NOT_FOUND);
}

TEST_CASE("raw bytes: APIC over a frame of another storage: a PIC of ID3v2.2, a compressed one; an encrypted one is not matched", "[tag-edit][picture][raw-bytes]") {
    const Bytes png = image("rgb.png"), jpg = image("baseline.jpg");
    SECTION("PIC") {
        const Bytes pic = cat({raw({0}), text_of("PNG"), raw({3}), text_of("a"), raw({0}), png});
        Disk d(cat({ib::tag_bytes(2, 0, cat({text_of("PIC"), raw({0, static_cast<int>(pic.size() >> 8), static_cast<int>(pic.size() & 0xFF)}), pic})), audio()}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        const std::vector<Pic> before = pictures(h);
        REQUIRE(before.size() == 1);
        int64_t id = 0;
        REQUIRE(set_bytes(h, tag_of_type(h, AG4_TAG_ID3V2_2), "APIC", apic_body(3, "image/jpeg", 3, "a", jpg), &id) == AG4_OK);
        CHECK(id == before[0].item);
        REQUIRE(saved(save(h)));
        const std::vector<Pic> p = pictures_of(d.path);
        REQUIRE(p.size() == 1);
        check_picture(p[0], 3, "a", "baseline.jpg");
    }
    SECTION("compressed: the flags of the old frame go with its bytes") {
        const Bytes body = apic_body(3, "image/png", 3, "a", png);
        // ID3v2.3.0 3.3.1 i: the flag 0x0080, four bytes with the size before the compression; a zlib stream of one stored block (RFC 1950, RFC 1951 3.2.4)
        uint32_t a = 1, b = 0;
        for (const std::byte x : body) { a = (a + std::to_integer<uint32_t>(x)) % 65521; b = (b + a) % 65521; }
        const auto n = static_cast<int>(body.size());
        const Bytes stored = cat({raw({0, 0, n >> 8, n & 0xFF, 0x78, 0x01, 1, n & 0xFF, n >> 8, ~n & 0xFF, (~n >> 8) & 0xFF}), body,
                                  raw({static_cast<int>(b >> 8), static_cast<int>(b & 0xFF), static_cast<int>(a >> 8), static_cast<int>(a & 0xFF)})});
        Disk d(cat({ib::tag_bytes(3, 0, ib::frame("APIC", stored, 0x0080, 3)), audio()}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(pictures(h).size() == 1);
        int64_t id = 0;
        REQUIRE(set_bytes(h, tag_of_type(h, AG4_TAG_ID3V2_3), "APIC", apic_body(3, "image/jpeg", 3, "a", jpg), &id) == AG4_OK);
        CHECK(id == pictures(h)[0].item);
        REQUIRE(saved(save(h)));
        const std::vector<Pic> p = pictures_of(d.path);
        REQUIRE(p.size() == 1);
        check_picture(p[0], 3, "a", "baseline.jpg");
    }
    SECTION("encrypted") {
        const Bytes secret = ib::frame("APIC", cat({raw({0x80}), apic_body(3, "image/png", 3, "a", png)}), 0x0040, 3);
        Disk d(cat({ib::tag_bytes(3, 0, secret), audio()}));
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        REQUIRE(pictures(h).empty());
        const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
        int64_t id = 0;
        REQUIRE(set_bytes(h, tag, "APIC", apic_body(3, "image/jpeg", 3, "a", jpg), &id) == AG4_OK);
        CHECK(id != item_ids(h, tag).at(0));
        REQUIRE(saved(save(h)));
        CHECK(holds(d.contents(), secret));
        CHECK(pictures_of(d.path).size() == 1);
    }
}

TEST_CASE("raw bytes: a text frame by bytes reads back as its values, and a further value goes behind them", "[tag-edit][picture][raw-bytes]") {
    const bool existing = GENERATE(false, true);
    CAPTURE(existing);
    Disk d(existing ? cat({id3v2(4, {text_frame("TIT2", "old", 4)}), audio()}) : audio());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = existing ? tag_of_type(h, AG4_TAG_ID3V2_4) : new_tag(h, AG4_TAG_ID3V2_4);
    int64_t title = 0, user = 0, same = 0, other = 0;
    REQUIRE(set_bytes(h, tag, "TIT2", raw({3, 'A', 0, 'B'}), &title) == AG4_OK);
    REQUIRE(set_bytes(h, tag, "TXXX", raw({3, 'd', 0, 'v'}), &user) == AG4_OK);
    REQUIRE(set_bytes(h, tag, "TXXX", raw({3, 'd', 0, 'w'}), &same) == AG4_OK);
    REQUIRE(set_bytes(h, tag, "TXXX", raw({3, 'e', 0, 'x'}), &other) == AG4_OK);
    CHECK(same == user);
    CHECK(other != user);
    REQUIRE(ag4_append_item_text(h.file, title, "C", nullptr) == AG4_OK);
    REQUIRE(ag4_append_item_text(h.file, user, "z", nullptr) == AG4_OK);
    REQUIRE(saved(save(h)));
    Handle back;
    REQUIRE(open(back, d.path) == AG4_OK);
    const int64_t now = tag_of_type(back, AG4_TAG_ID3V2_4);
    const auto titles = items_of_key(back, now, "TIT2"), users = items_of_key(back, now, "TXXX");
    REQUIRE(titles.size() == 1);
    REQUIRE(users.size() == 2);
    CHECK(texts_of(back, titles[0]) == std::vector<std::string>{"A", "B", "C"});
    CHECK(texts_of(back, users[0]) == std::vector<std::string>{"w", "z"});
    CHECK(texts_of(back, users[1]) == std::vector<std::string>{"x"});
}

TEST_CASE("raw bytes: a text frame whose bytes have no readable text is written as given; a further value is refused until a text is set", "[tag-edit][picture][raw-bytes]") {
    const bool existing = GENERATE(false, true);
    CAPTURE(existing);
    Disk d(existing ? cat({id3v2(4, {text_frame("TIT2", "old", 4)}), audio()}) : audio());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = existing ? tag_of_type(h, AG4_TAG_ID3V2_4) : new_tag(h, AG4_TAG_ID3V2_4);
    int64_t id = 0;
    REQUIRE(set_bytes(h, tag, "TIT2", raw({9, 'A', 'B'}), &id) == AG4_OK);   // no encoding 9
    CHECK(ag4_append_item_text(h.file, id, "C", nullptr) == AG4_UNSUPPORTED);
    SECTION("written as given") {
        REQUIRE(saved(save(h)));
        CHECK(holds(d.contents(), cat({text_of("TIT2"), raw({0, 0, 0, 3, 0, 0, 9, 'A', 'B'})})));
    }
    SECTION("a text again") {
        REQUIRE(ag4_replace_item_text(h.file, id, "D", nullptr) == AG4_OK);
        REQUIRE(ag4_append_item_text(h.file, id, "E", nullptr) == AG4_OK);
        REQUIRE(saved(save(h)));
        Handle back;
        REQUIRE(open(back, d.path) == AG4_OK);
        CHECK(texts_of(back, items_of_key(back, tag_of_type(back, AG4_TAG_ID3V2_4), "TIT2").at(0)) == std::vector<std::string>{"D", "E"});
    }
}

TEST_CASE("raw bytes: TIT2 by bytes, by field and by text in one set is one frame, and the last call decides", "[tag-edit][picture][raw-bytes]") {
    const int last = GENERATE(0, 1, 2);
    CAPTURE(last);
    Disk d(audio());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = new_tag(h, AG4_TAG_ID3V2_4);
    for (int k = 1; k <= 3; ++k) {
        const int which = (last + k) % 3;
        if (which == 0) REQUIRE(set_bytes(h, tag, "TIT2", raw({3, 'b'})) == AG4_OK);
        if (which == 1) REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "f", nullptr) == AG4_OK);
        if (which == 2) REQUIRE(ag4_set_item_text(h.file, tag, "TIT2", nullptr, nullptr, "t", nullptr, nullptr) == AG4_OK);
    }
    REQUIRE(saved(save(h)));
    Handle back;
    REQUIRE(open(back, d.path) == AG4_OK);
    const auto titles = items_of_key(back, tag_of_type(back, AG4_TAG_ID3V2_4), "TIT2");
    REQUIRE(titles.size() == 1);
    CHECK(texts_of(back, titles[0]) == std::vector<std::string>{last == 0 ? "b" : last == 1 ? "f" : "t"});
}

TEST_CASE("raw bytes: a field that keeps the other part of TRCK takes it from the bytes, not from the old frame", "[tag-edit][picture][raw-bytes]") {
    Disk d(cat({id3v2(4, {text_frame("TRCK", "1/9", 4)}), audio()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_4);
    REQUIRE(set_bytes(h, tag, "TRCK", raw({3, '5'})) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TRACK_TOTAL, "12", nullptr) == AG4_OK);
    REQUIRE(saved(save(h)));
    Handle back;
    REQUIRE(open(back, d.path) == AG4_OK);
    CHECK(texts_of(back, items_of_key(back, tag_of_type(back, AG4_TAG_ID3V2_4), "TRCK").at(0)) == std::vector<std::string>{"5/12"});
}

TEST_CASE("raw bytes: an APE cover item goes by its key, over a cover of the file too; a text item keeps its kind", "[tag-edit][picture][raw-bytes]") {
    Disk d(cat({audio(), ape_tag(2000, {ape_item("Cover Art (Front)", cover_value("f.jpg", image("baseline.jpg")), 2), ape_item("Cover Art (Back)", text_of("a text"))})}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_APE2);
    int64_t id = 0;
    REQUIRE(set_bytes(h, tag, "cover art (front)", cover_value("x.png", image("rgb.png")), &id) == AG4_OK);
    CHECK(id == pictures(h).at(0).item);
    CHECK(set_bytes(h, tag, "Cover Art (Back)", cover_value("x.png", image("rgb.png"))) == AG4_UNSUPPORTED);
    REQUIRE(saved(save(h)));
    const std::vector<Pic> p = pictures_of(d.path);
    REQUIRE(p.size() == 1);
    check_picture(p[0], 3, "x.png", "rgb.png", true);
}

TEST_CASE("raw bytes: pictures written as bytes and as Vorbis fields count for MaxPicturesPerFile, so that the file saved can be opened", "[tag-edit][picture][raw-bytes]") {
    Options one({{AG4_OPT_MAX_PICTURES_PER_FILE, 1}});
    const Bytes png = image("rgb.png");
    SECTION("ID3v2") {
        Disk d(audio());
        Handle h;
        REQUIRE(open(h, d.path, &one.call) == AG4_OK);
        const int64_t tag = new_tag(h, AG4_TAG_ID3V2_4);
        int64_t id = 0;
        REQUIRE(set_bytes(h, tag, "APIC", apic_body(4, "image/png", 3, "a", png), &id) == AG4_OK);
        CHECK(set_bytes(h, tag, "APIC", apic_body(4, "image/png", 3, "b", png)) == AG4_LIMIT_EXCEEDED);
        CHECK(add(h, tag, 4, "c", png) == AG4_LIMIT_EXCEEDED);
        REQUIRE(set_bytes(h, tag, "APIC", apic_body(4, "image/png", 4, "a", png)) == AG4_OK);   // the same frame
        REQUIRE(remove_picture(h, id) == AG4_OK);
        REQUIRE(set_bytes(h, tag, "APIC", apic_body(4, "image/png", 3, "b", png)) == AG4_OK);
        CHECK(save(h) == AG4_OK);
    }
    SECTION("APE") {
        Disk d(audio());
        Handle h;
        REQUIRE(open(h, d.path, &one.call) == AG4_OK);
        const int64_t tag = new_tag(h, AG4_TAG_APE2);
        REQUIRE(set_bytes(h, tag, "Cover Art (Front)", cover_value("a", png)) == AG4_OK);
        CHECK(set_bytes(h, tag, "Cover Art (Back)", cover_value("a", png)) == AG4_LIMIT_EXCEEDED);
        REQUIRE(set_bytes(h, tag, "Data", png) == AG4_OK);   // no picture for a reader
        CHECK(save(h) == AG4_OK);
    }
    SECTION("Vorbis comment") {
        const std::string block = fbl::base64(fbl::picture(3, "image/png", "front", 2, 3, 24, 0, png).payload);
        Disk d(flac_of({fbl::vorbis_comment("ref", {"TITLE=x", "METADATA_BLOCK_PICTURE=" + block}), fbl::padding(100)}), "song.flac");
        const Bytes before = d.contents();
        Handle h;
        REQUIRE(open(h, d.path, &one.call) == AG4_OK);
        const int64_t tag = tag_of_type(h, AG4_TAG_VORBIS_COMMENT);
        const int64_t old = pictures(h).at(0).item;
        REQUIRE(ag4_append_item_text(h.file, old, "abc", nullptr) == AG4_OK);   // no picture for a reader
        REQUIRE(ag4_set_item_text(h.file, tag, "COVERART", nullptr, nullptr, fbl::base64(png).c_str(), nullptr, nullptr) == AG4_OK);
        CHECK(save(h) == AG4_LIMIT_EXCEEDED);
        CHECK(d.contents() == before);
        REQUIRE(ag4_replace_item_text(h.file, old, "no picture", nullptr) == AG4_OK);
        std::string why;
        CHECK(save(h, nullptr, nullptr, &why) == AG4_OK);
        CHECK(why.empty());
        Handle back;
        CHECK(open(back, d.path, &one.call) == AG4_OK);
        CHECK(pictures_of(d.path).size() == 1);
    }
}

// ---- the review of the branch (2026-12-24)

TEST_CASE("raw bytes: a picture of the file written over by bytes is removed by its item ID and by its picture ID", "[tag-edit][picture][raw-bytes][review]") {
    const bool ape = GENERATE(false, true);
    const bool by_item = GENERATE(false, true);
    CAPTURE(ape, by_item);
    const Bytes png = image("rgb.png"), jpg = image("baseline.jpg");
    Disk d(ape ? cat({audio(), ape_tag(2000, {ape_item("Title", text_of("x")), ape_item("Cover Art (Front)", cover_value("d", jpg), 2)})})
               : cat({id3v2(3, {apic_frame(3, "image/jpeg", 3, "d", jpg), apic_frame(3, "image/jpeg", 4, "stays", jpg)}), audio()}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const Pic old = pictures(h).at(0);
    int64_t id = 0;
    REQUIRE(set_bytes(h, tag_of_type(h, ape ? AG4_TAG_APE2 : AG4_TAG_ID3V2_3), ape ? "Cover Art (Front)" : "APIC", ape ? cover_value("d", png) : apic_body(3, "image/png", 3, "d", png), &id) == AG4_OK);
    REQUIRE(id == old.item);
    REQUIRE(remove_picture(h, by_item ? id : old.id) == AG4_OK);
    CHECK(remove_picture(h, id) == AG4_NOT_FOUND);
    CHECK(remove_picture(h, old.id) == AG4_NOT_FOUND);
    REQUIRE(saved(save(h)));
    const std::vector<Pic> p = pictures_of(d.path);
    REQUIRE(p.size() == (ape ? 0u : 1u));
    if (!ape) check_picture(p[0], 4, "stays", "baseline.jpg");
}

TEST_CASE("raw bytes: a text item ID is no picture ID", "[tag-edit][picture][raw-bytes][review]") {
    Disk d(cat({audio(), ape_tag(2000, {ape_item("Title", text_of("x")), ape_item("Data", text_of("y"), 2)})}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int64_t id = 0;
    REQUIRE(set_bytes(h, tag_of_type(h, AG4_TAG_APE2), "Data", text_of("z"), &id) == AG4_OK);
    CHECK(remove_picture(h, id) == AG4_NOT_FOUND);
}

TEST_CASE("pictures: every picture field appended to a Vorbis comment counts for MaxPicturesPerFile", "[tag-edit][picture][flac][review]") {
    Options two({{AG4_OPT_MAX_PICTURES_PER_FILE, 2}});
    const std::string cover = fbl::base64(image("rgb.png"));
    Disk d(flac_of({fbl::vorbis_comment("ref", {"TITLE=x"}), fbl::padding(100)}), "song.flac");
    const Bytes before = d.contents();
    Handle h;
    REQUIRE(open(h, d.path, &two.call) == AG4_OK);
    int64_t id = 0;
    REQUIRE(ag4_set_item_text(h.file, tag_of_type(h, AG4_TAG_VORBIS_COMMENT), "COVERART", nullptr, nullptr, cover.c_str(), &id, nullptr) == AG4_OK);
    for (int i = 0; i < 3; ++i) REQUIRE(ag4_append_item_text(h.file, id, cover.c_str(), nullptr) == AG4_OK);
    CHECK(save(h) == AG4_LIMIT_EXCEEDED);
    CHECK(d.contents() == before);
}

TEST_CASE("raw bytes: an APE item with the key APIC is no picture", "[tag-edit][picture][raw-bytes][review]") {
    Options one({{AG4_OPT_MAX_PICTURES_PER_FILE, 1}});
    Disk d(audio());
    Handle h;
    REQUIRE(open(h, d.path, &one.call) == AG4_OK);
    const int64_t tag = new_tag(h, AG4_TAG_APE2);
    REQUIRE(set_bytes(h, tag, "APIC", text_of("data")) == AG4_OK);
    CHECK(add(h, tag, 3, "x", image("rgb.png")) == AG4_OK);
    CHECK(saved(save(h)));
}

TEST_CASE("pictures: the info about an unknown format goes with the picture that later bytes replace", "[tag-edit][picture][raw-bytes][review]") {
    const bool replaced = GENERATE(false, true);
    Disk d(audio());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = new_tag(h, AG4_TAG_ID3V2_4);
    REQUIRE(add(h, tag, 3, "x", text_of("no format")) == AG4_OK);
    if (replaced) REQUIRE(set_bytes(h, tag, "APIC", apic_body(4, "image/png", 3, "x", image("rgb.png"))) == AG4_OK);
    REQUIRE(saved(save(h)));
    CHECK((save_messages(h).find("was not recognised") != std::string::npos) == !replaced);
}

TEST_CASE("raw bytes: a further value behind bytes without text stays refused after a call for another field", "[tag-edit][raw-bytes][review]") {
    Disk d(audio());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = new_tag(h, AG4_TAG_ID3V2_4);
    int64_t id = 0;
    REQUIRE(set_bytes(h, tag, "TIT2", raw({0x09, 0x7A, 0x7A}), &id) == AG4_OK);
    REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_ARTIST, "someone", nullptr) == AG4_OK);
    CHECK(ag4_append_item_text(h.file, id, "x", nullptr) == AG4_UNSUPPORTED);
    REQUIRE(ag4_set_tag_field(h.file, tag, AG4_FIELD_TITLE, "a title", nullptr) == AG4_OK);
    CHECK(ag4_append_item_text(h.file, id, "x", nullptr) == AG4_OK);
    CHECK(saved(save(h)));
}

// ---- 17: the tags around a FLAC stream and a WAV or AIFF form (the caller decides, A3)

namespace {

enum class Around { Flac, Wav, Aiff };

// A file of the container with `front` in front of its form or stream and `behind` behind it; it holds texts and, with `chunk`, an id3 chunk (a run of
// PICTURE blocks in a FLAC file).
Bytes around_file(Around k, const Bytes& front, const Bytes& behind, bool chunk = false) {
    const Bytes inner = id3v2(3, {text_frame("TIT2", "Chunk", 3)}, 0);
    if (k == Around::Flac) {
        std::vector<fbl::Block> blocks{fbl::vorbis_comment("ref", {"TITLE=Comment"})};
        if (chunk) blocks.push_back(picture_block(3, "block", "grey.png"));
        blocks.push_back(fbl::padding(100));
        return cat({flac_of(blocks, front), behind});
    }
    std::vector<rb::Chunk> middle{k == Around::Wav ? rb::list("INFO", {rb::zstr("INAM", "Info")}) : rb::text("NAME", "Text")};
    if (chunk) middle.push_back(rb::id3(inner, k == Around::Aiff));
    return cat({k == Around::Wav ? wav_of(middle, front) : aiff_of(middle, front), behind});
}

const char* around_name(Around k) { return k == Around::Flac ? "song.flac" : k == Around::Wav ? "song.wav" : "song.aiff"; }

std::vector<uint8_t> digest_of(const std::string& path) {
    Handle h;
    REQUIRE(open(h, path) == AG4_OK);
    std::vector<uint8_t> out(32);
    int32_t needed = 0;
    REQUIRE(ag4_audio_digest(h.file, AG4_DIGEST_SHA256, nullptr, out.data(), static_cast<int32_t>(out.size()), &needed, nullptr) == AG4_OK);
    return out;
}

bool contains(const Bytes& b, const Bytes& part) { return std::search(b.begin(), b.end(), part.begin(), part.end()) != b.end(); }

}  // namespace

TEST_CASE("pictures: around: the ID3v2 tag in front of a stream or form takes a picture; everything behind the tag stays", "[tag-edit][picture][around]") {
    const Around k = GENERATE(Around::Flac, Around::Wav, Around::Aiff);
    const int version = GENERATE(3, 4);
    INFO(around_name(k) << ", version " << version);
    const Bytes title = text_frame("TIT2", "Front", version);
    const Bytes rest = around_file(k, {}, cat({ape_tag(2000, {ape_item("Title", text_of("Behind"))}, true), wc::id3v1_tag()}), true);
    Disk d(cat({id3v2(version, {title}), rest}), around_name(k));
    const std::vector<uint8_t> digest = digest_of(d.path);
    Handle h;
    const Options latin1({{AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_LATIN1}});   // the frame of the expected bytes
    REQUIRE(open(h, d.path, &latin1.call) == AG4_OK);
    const size_t before = pictures(h).size();
    int64_t id = 0;
    REQUIRE(add(h, tag_of_type(h, version == 3 ? AG4_TAG_ID3V2_3 : AG4_TAG_ID3V2_4), 3, "front", image("rgb.png"), &id) == AG4_OK);
    REQUIRE(saved(save(h)));
    const Bytes after = d.contents();
    CHECK(tail(after, rest.size()) == rest);
    CHECK(contains(Bytes(after.begin(), after.end() - static_cast<std::ptrdiff_t>(rest.size())), cat({title, apic_frame(version, "image/png", 3, "front", image("rgb.png"))})));
    CHECK(digest_of(d.path) == digest);
    const std::vector<Pic> p = pictures_of(d.path);
    REQUIRE(p.size() == before + 1);
    check_picture(p.front(), 3, "front", "rgb.png");
    // and it goes again, by its picture ID
    Handle again;
    REQUIRE(open(again, d.path) == AG4_OK);
    REQUIRE(remove_picture(again, p.front().id) == AG4_OK);
    REQUIRE(saved(save(again)));
    const Bytes last = d.contents();
    CHECK(tail(last, rest.size()) == rest);
    CHECK_FALSE(contains(last, image("rgb.png")));
    CHECK(contains(last, title));
    CHECK(pictures_of(d.path).size() == before);
}

TEST_CASE("pictures: around: the APE v2 tag behind a stream or form takes a picture; everything in front of it and behind it stays", "[tag-edit][picture][around]") {
    const Around k = GENERATE(Around::Flac, Around::Wav, Around::Aiff);
    const bool header = GENERATE(false, true);
    INFO(around_name(k) << (header ? ", with a header" : ", without a header"));
    const Bytes title = ape_item("Title", text_of("Behind"));
    const Bytes front = around_file(k, id3v2(3, {text_frame("TIT2", "Front", 3)}), {});
    Disk d(cat({front, ape_tag(2000, {title}, header), wc::id3v1_tag()}), around_name(k));
    const std::vector<uint8_t> digest = digest_of(d.path);
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(add(h, tag_of_type(h, AG4_TAG_APE2), 3, "front.png", image("rgb.png")) == AG4_OK);
    REQUIRE(saved(save(h)));
    CHECK(d.contents() == cat({front, ape_tag(2000, {title, ape_item("Cover Art (Front)", cover_value("front.png", image("rgb.png")), 2)}, header), wc::id3v1_tag()}));
    CHECK(digest_of(d.path) == digest);
    const std::vector<Pic> p = pictures_of(d.path);
    REQUIRE(p.size() == 1);
    check_picture(p[0], 3, "front.png", "rgb.png", true);
}

TEST_CASE("pictures: around: a cover of 1 MiB in the tag in front: the file is still found, with the same audio", "[tag-edit][picture][around]") {
    const Around k = GENERATE(Around::Flac, Around::Wav, Around::Aiff);
    INFO(around_name(k));
    const Bytes rest = around_file(k, {}, {});
    Disk d(cat({id3v2(3, {text_frame("TIT2", "Front", 3)}), rest}), around_name(k));
    const std::vector<uint8_t> digest = digest_of(d.path);
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const Bytes cover = big_png(1 << 20);
    REQUIRE(add(h, tag_of_type(h, AG4_TAG_ID3V2_3), 3, "", cover) == AG4_OK);
    REQUIRE(saved(save(h)));
    CHECK(tail(d.contents(), rest.size()) == rest);
    CHECK(digest_of(d.path) == digest);
    const std::vector<Pic> p = pictures_of(d.path);
    REQUIRE(p.size() == 1);
    CHECK(p[0].data == cover);
}

TEST_CASE("pictures: around: a picture in the tag in front, a general field and a call for the chunk in one set: nothing gets lost", "[tag-edit][picture][around]") {
    const Around k = GENERATE(Around::Flac, Around::Wav, Around::Aiff);
    const int order = GENERATE(0, 1, 2);   // the field call in front of, between and behind the calls per tag
    INFO(around_name(k) << ", order " << order);
    Disk d(around_file(k, id3v2(3, {text_frame("TIT2", "Front", 3)}), {}, true), around_name(k));
    const std::vector<uint8_t> digest = digest_of(d.path);
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t inner = tag_of_type(h, k == Around::Flac ? AG4_TAG_FLAC_PICTURES : AG4_TAG_ID3V2_IN_CONTAINER);
    const size_t before = pictures(h).size();
    const auto field = [&](int at) {
        if (order == at) REQUIRE(ag4_set_field(h.file, AG4_FIELD_ALBUM, "Album", nullptr) == AG4_OK);
    };
    field(0);
    REQUIRE(add(h, tag_of_type(h, AG4_TAG_ID3V2_3), 3, "front", image("rgb.png")) == AG4_OK);
    field(1);
    REQUIRE(add(h, inner, 4, "inner", image("baseline.jpg")) == AG4_OK);
    field(2);
    REQUIRE(saved(save(h)));
    CHECK(digest_of(d.path) == digest);
    Handle back;
    REQUIRE(open(back, d.path) == AG4_OK);
    const std::vector<Pic> p = pictures(back);
    REQUIRE(p.size() == before + 2);
    check_picture(p.front(), 3, "front", "rgb.png");
    CHECK(p.front().tag == tag_of_type(back, AG4_TAG_ID3V2_3));
    check_picture(p.back(), 4, "inner", "baseline.jpg");
    int32_t needed = 0;
    std::vector<char> album(32);
    REQUIRE(ag4_get_field(back.file, AG4_FIELD_ALBUM, album.data(), 32, &needed, nullptr) == AG4_OK);
    CHECK(std::string(album.data()) == "Album");
}

TEST_CASE("pictures: around: an add that is withdrawn writes nothing, a replacement in one set leaves the new picture", "[tag-edit][picture][around]") {
    const Around k = GENERATE(Around::Flac, Around::Wav, Around::Aiff);
    INFO(around_name(k));
    const Bytes original = around_file(k, id3v2(3, {text_frame("TIT2", "Front", 3), apic_frame(3, "image/png", 3, "front", image("rgb.png"))}), {});
    Disk d(original, around_name(k));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const int64_t tag = tag_of_type(h, AG4_TAG_ID3V2_3);
    int64_t id = 0;
    CHECK(add(h, tag, 3, "front", image("grey.png")) == AG4_ALREADY_EXISTS);
    REQUIRE(add(h, tag, 4, "back", image("grey.png"), &id) == AG4_OK);
    REQUIRE(remove_picture(h, id) == AG4_OK);
    REQUIRE(saved(save(h)));
    CHECK(d.contents() == original);
    REQUIRE(remove_picture(h, pictures(h).at(0).id) == AG4_OK);
    REQUIRE(add(h, tag_of_type(h, AG4_TAG_ID3V2_3), 3, "front", image("baseline.jpg")) == AG4_OK);
    REQUIRE(saved(save(h)));
    const std::vector<Pic> p = pictures_of(d.path);
    REQUIRE(p.size() == 1);
    check_picture(p[0], 3, "front", "baseline.jpg");
}

TEST_CASE("pictures: around: an APE tag at the start takes a picture, also one of 1 MiB; the tag at the end and all behind the tag stay (A4)", "[tag-edit][picture][around][ape-start]") {
    const int k = GENERATE(0, 1, 2, 3);   // MPEG audio, FLAC, WAV, AIFF
    const bool large = GENERATE(false, true);
    const bool v2_first = GENERATE(false, true);
    const char* const name = k == 0 ? "song.mp3" : around_name(static_cast<Around>(k - 1));
    INFO(name << (large ? ", 1 MiB" : "") << (v2_first ? ", an ID3v2 tag in front of it" : ", an ID3v2 tag behind it"));
    const Bytes title = ape_item("Title", text_of("Start"));
    const Bytes v2 = id3v2(3, {text_frame("TIT2", "Front", 3)});
    const Bytes end = cat({ape_tag(2000, {ape_item("Title", text_of("End"))}, true), wc::id3v1_tag()});
    const Bytes rest = k == 0 ? cat({audio(), end}) : around_file(static_cast<Around>(k - 1), {}, end);
    const auto file = [&](const Bytes& tag) { return v2_first ? cat({v2, tag, rest}) : cat({tag, v2, rest}); };
    Disk d(file(ape_tag(2000, {title}, true)), name);
    const std::vector<uint8_t> digest = digest_of(d.path);
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const std::vector<int64_t> tags = tags_of_type(h, AG4_TAG_APE2);
    REQUIRE(tags.size() == 2);
    const Bytes cover = large ? big_png(1 << 20) : image("rgb.png");
    REQUIRE(add(h, tags[0], 3, "f.png", cover) == AG4_OK);
    REQUIRE(saved(save(h)));
    CHECK(d.contents() == file(ape_tag(2000, {title, ape_item("Cover Art (Front)", cover_value("f.png", cover), 2)}, true)));
    CHECK(digest_of(d.path) == digest);
    const std::vector<Pic> p = pictures_of(d.path);
    REQUIRE(p.size() == 1);
    CHECK(p[0].data == cover);
}

// The review of 2026-12-24: the reader finds a tag at the start by its header (version 2 only) and takes the version from the footer.  Written as version 1, without a
// header, the tag would be lost.
TEST_CASE("tag edit: an APE tag at the start whose footer says version 1 is not changed, in no file type: nothing is lost", "[tag-edit][around][ape-start]") {
    const int k = GENERATE(0, 1, 2, 3);   // MPEG audio, FLAC, WAV, AIFF
    const char* const name = k == 0 ? "song.mp3" : around_name(static_cast<Around>(k - 1));
    INFO(name);
    Bytes tag = ape_tag(2000, {ape_item("Title", text_of("Start"))}, true);
    tag[tag.size() - 32 + 8] = std::byte{0xE8};   // the version in the footer: 1000
    tag[tag.size() - 32 + 9] = std::byte{0x03};
    const Bytes rest = k == 0 ? audio() : around_file(static_cast<Around>(k - 1), {}, {});
    const Bytes original = cat({tag, rest});
    Disk d(original, name);
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const std::vector<int64_t> tags = tags_of_type(h, AG4_TAG_APE1);
    REQUIRE(tags.size() == 1);
    ag4_error* e = nullptr;
    CHECK(ag4_set_tag_field(h.file, tags[0], AG4_FIELD_TITLE, "New", &e) == AG4_UNSUPPORTED);
    CHECK(message_of(e) == "the header of the APE tag at the start says version 2, its footer version 1: it can be removed, not changed");
    CHECK(ag4_set_item_text(h.file, tags[0], "Mood", nullptr, nullptr, "x", nullptr, nullptr) == AG4_UNSUPPORTED);
    CHECK(d.contents() == original);
    REQUIRE(ag4_remove_tag(h.file, tags[0], nullptr) == AG4_OK);
    REQUIRE(saved(save(h)));
    CHECK(d.contents() == rest);
}
