// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The pictures of the tests of writing per tag, step 5 (plan 2026-11-13-tag-level-pictures.md): the images of tests/data/images with their format and size from
// cases.inc (written by Pillow, never from image_info), the media types and extensions of P6 by hand, the bytes of an APIC frame, an APE cover item and a FLAC
// PICTURE block from their specifications, the pictures of a handle as the C API reads them, and the random picture operations of the property tests with
// their expectation.  Nothing here is computed by the library.

#include "catch2/catch_amalgamated.hpp"
#include "support/flac_builder.hpp"
#include "support/id3v2_builder.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace pictest {

using Bytes = std::vector<std::byte>;

// ---- the images

struct ImageCase {
    const char* name;
    int32_t format, width, height, depth;
};

inline const ImageCase kImages[] = {
#include "../data/images/cases.inc"
};

inline ImageCase image_case(const std::string& name) {   // by value: gcc -Wdangling-reference on a temporary name
    for (const ImageCase& c : kImages)
        if (name == c.name) return c;
    throw std::runtime_error("no image " + name);
}

// The bytes of an image of tests/data/images, read once (a copy: gcc -Wdangling-reference on a temporary name).
inline Bytes image(const std::string& name) {
    static std::map<std::string, Bytes> cache;
    const auto it = cache.find(name);
    if (it != cache.end()) return it->second;
    std::ifstream in(std::string(AG4_TEST_DATA_DIR) + "/images/" + name, std::ios::binary);
    if (!in.good()) throw std::runtime_error("cannot read the image " + name);   // no REQUIRE: the number of assertions would depend on the parts of the suite
    const std::vector<char> chars((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Bytes out(chars.size());
    std::transform(chars.begin(), chars.end(), out.begin(), [](char c) { return static_cast<std::byte>(c); });
    return cache.emplace(name, std::move(out)).first->second;
}

// The media type and the extension of a format (P6: the IANA media type registry, written here by hand, not taken from the library).
inline std::string mime_of(int32_t format) {
    switch (format) {
        case AG4_IMAGE_JPEG: return "image/jpeg";
        case AG4_IMAGE_PNG: return "image/png";
        case AG4_IMAGE_GIF: return "image/gif";
        case AG4_IMAGE_BMP: return "image/bmp";
        case AG4_IMAGE_TIFF: return "image/tiff";
        case AG4_IMAGE_WEBP: return "image/webp";
        case AG4_IMAGE_AVIF: return "image/avif";
        default: return "?";
    }
}

inline std::string extension_of(int32_t format) {
    switch (format) {
        case AG4_IMAGE_JPEG: return "jpg";
        case AG4_IMAGE_PNG: return "png";
        case AG4_IMAGE_GIF: return "gif";
        case AG4_IMAGE_BMP: return "bmp";
        case AG4_IMAGE_TIFF: return "tif";
        case AG4_IMAGE_WEBP: return "webp";
        case AG4_IMAGE_AVIF: return "avif";
        default: return "?";
    }
}

// The names of the APE cover keys "Cover Art (<name>)" by picture type (P10: the saved wiki page "APE key" of 2026-11-06, as tools/check/ape_tag_reference.py).
inline const char* const kApeCoverNames[21] = {
    "Other",    "Icon",     "Other Icon",         "Front",            "Back",               "Leaflet",       "Media", "Lead Artist",  "Artist",        "Conductor", "Band",
    "Composer", "Lyricist", "Recording Location", "During Recording", "During Performance", "Video Capture", "Fish",  "Illustration", "Band Logotype", "Publisher Logotype"};

// ---- the bytes of the tags

inline Bytes text_bytes(const std::string& s) {
    Bytes b;
    for (const char c : s) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    return b;
}

inline Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const Bytes& p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}

// APIC in ISO-8859-1 (ID3v2.3.0 4.15, ID3v2.4.0 4.14): encoding 0, the MIME type and a NUL, the type, the description and a NUL, the data; flags 0.
inline Bytes apic_frame(int version, const std::string& mime, int type, const std::string& description, const Bytes& data) {
    namespace ib = id3v2_builder;
    return ib::frame("APIC", cat({ib::b({0}), text_bytes(mime), ib::b({0, type}), text_bytes(description), ib::b({0}), data}), 0, version);
}

// An ID3v2 tag as writecheck::id3v2_tag builds it (TIT2 and TPE1 in ISO-8859-1, then `total - 10 - 2 frames` bytes of padding), with `extra` frames behind
// TPE1: the padding stays the same, the tag grows by the extra frames.  Without extra frames it is byte for byte writecheck::id3v2_tag.
inline Bytes id3v2_tag_with(size_t total, const std::string& title, const std::string& artist, int version, const std::vector<Bytes>& extra) {
    namespace ib = id3v2_builder;
    const auto text_frame = [&](const char* id, const std::string& value) {
        Bytes data = ib::b({0});
        ib::put(data, ib::text(value));
        return ib::frame(id, data, 0, version);
    };
    Bytes body = text_frame("TIT2", title);
    ib::put(body, text_frame("TPE1", artist));
    const size_t padding = total - 10 - body.size();
    for (const Bytes& f : extra) ib::put(body, f);
    return ib::tag_bytes(version, 0, body, padding);
}

inline void put_le32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}

// An APE item (the APE specification: value size, flags, key, NUL, value).
inline Bytes ape_item(const std::string& key, const Bytes& value, uint32_t flags = 0) {
    Bytes b;
    put_le32(b, static_cast<uint32_t>(value.size()));
    put_le32(b, flags);
    const Bytes k = text_bytes(key);
    b.insert(b.end(), k.begin(), k.end());
    b.push_back(std::byte{0});
    b.insert(b.end(), value.begin(), value.end());
    return b;
}

// A cover item (P10): the key of the type, binary (flags 0x02), the file name, a NUL, the image.
inline Bytes ape_cover_item(int type, const std::string& file_name, const Bytes& data) {
    return ape_item(std::string("Cover Art (") + kApeCoverNames[type] + ")", cat({text_bytes(file_name), Bytes{std::byte{0}}, data}), 2);
}

// An APE v2 tag with a footer only, the items in the given order.
inline Bytes ape_tag_of(const std::vector<Bytes>& items) {
    Bytes body;
    for (const Bytes& i : items) body.insert(body.end(), i.begin(), i.end());
    Bytes footer = text_bytes("APETAGEX");
    put_le32(footer, 2000);
    put_le32(footer, static_cast<uint32_t>(body.size() + 32));
    put_le32(footer, static_cast<uint32_t>(items.size()));
    put_le32(footer, 0);
    footer.resize(32, std::byte{0});
    return cat({body, footer});
}

// A PICTURE block (RFC 9639 8.8) of an image of cases.inc: its media type, size and depth, the colour count 0.
inline testsupport::flacb::Block flac_picture_block(int type, const std::string& description, const std::string& image_name) {
    const ImageCase c = image_case(image_name);
    return testsupport::flacb::picture(static_cast<uint32_t>(type), mime_of(c.format), description, static_cast<uint32_t>(c.width), static_cast<uint32_t>(c.height),
                                       static_cast<uint32_t>(c.depth), 0, image(image_name));
}

// ---- the pictures of a handle

struct Pic {
    int64_t id = 0, tag = 0, item = 0;
    int32_t type = -1, format = 0, width = 0, height = 0, depth = 0;
    std::string mime, description;
    Bytes data;
};

inline std::string picture_string(ag4_file* f, int64_t id, int32_t which) {
    int32_t needed = 0;
    ag4_get_picture_string(f, id, which, nullptr, 0, &needed, nullptr);
    std::string out(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_picture_string(f, id, which, out.data(), needed, &needed, nullptr) == AG4_OK);
    while (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

inline std::vector<Pic> read_pictures(ag4_file* f) {
    int32_t n = 0;
    REQUIRE(ag4_list_pictures(f, nullptr, 0, &n, nullptr) == AG4_OK);
    std::vector<int64_t> ids(static_cast<size_t>(n));
    if (n > 0) REQUIRE(ag4_list_pictures(f, ids.data(), n, &n, nullptr) == AG4_OK);
    std::vector<Pic> out;
    for (const int64_t id : ids) {
        Pic p;
        p.id = id;
        ag4_picture_info info{};
        info.struct_size = sizeof info;
        REQUIRE(ag4_get_picture_info(f, id, &info, nullptr) == AG4_OK);
        p.tag = info.tag_id;
        p.item = info.item_id;
        p.type = info.type;
        p.format = info.image_format;
        p.width = info.width;
        p.height = info.height;
        p.depth = info.depth;
        p.mime = picture_string(f, id, AG4_PICTURE_TEXT_MIME);
        p.description = picture_string(f, id, AG4_PICTURE_TEXT_DESCRIPTION);
        int32_t needed = 0;
        ag4_read_picture(f, id, nullptr, nullptr, 0, &needed, nullptr);
        p.data.resize(static_cast<size_t>(needed));
        if (needed > 0) REQUIRE(ag4_read_picture(f, id, nullptr, reinterpret_cast<uint8_t*>(p.data.data()), needed, &needed, nullptr) == AG4_OK);
        out.push_back(std::move(p));
    }
    return out;
}

// ---- the random picture operations of the property tests

enum class Kind { Id3v2, Ape, Flac };

// A picture as it must read back: its type, its description (an APE cover item with an empty one reads back as cover.<ext>, O4), the image of cases.inc, and the IDs
// the calls take (of the model, or the provisional ID of an add, which names the picture and its item, P1).
struct Want {
    int64_t id = 0, item = 0;
    int32_t type = 0;
    std::string description, image;
};

// The pictures of one tag: those it holds in its order, as the file will hold them after the save.
struct TagPictures {
    Kind kind = Kind::Id3v2;
    int version = 3;               // of an ID3v2 tag: the frames the file holds are built in it
    std::vector<Want> live;
    bool any_change = false;       // a picture operation was accepted on this tag
};

struct PicCounts {
    int adds = 0, removals_by_picture = 0, removals_by_item = 0, replaces = 0, duplicates_refused = 0, refused_tags = 0, refused_saves = 0;
};

inline ImageCase random_image(std::mt19937& prng) { return kImages[prng() % (sizeof kImages / sizeof kImages[0])]; }

// The status an add must get (P8): an ID3v2 tag refuses a description a live APIC has, an APE tag a cover key a live item has (the 21 names differ, so: the type);
// a run of PICTURE blocks takes any.
inline bool duplicate(const TagPictures& t, int32_t type, const std::string& description) {
    for (const Want& w : t.live) {
        if (t.kind == Kind::Id3v2 && w.description == description) return true;
        if (t.kind == Kind::Ape && w.type == type) return true;
    }
    return false;
}

// One add into the tag: a random image and type, a fresh description, or (one in five) one the tag holds; AG4_ALREADY_EXISTS exactly when P8 says so.
inline void add_one(ag4_file* f, int64_t tag, TagPictures& t, std::mt19937& prng, int& serial, PicCounts& counts, std::string& trace, int32_t type, std::string description) {
    const ImageCase c = random_image(prng);
    const bool dup = duplicate(t, type, description);
    int64_t id = 0;
    const Bytes data = image(c.name);
    const ag4_status st = ag4_add_picture(f, tag, type, description.c_str(), reinterpret_cast<const uint8_t*>(data.data()), static_cast<int32_t>(data.size()), &id, nullptr);
    trace += " add_picture " + std::to_string(type) + " \"" + description + "\" " + c.name + (dup ? " (duplicate)" : "") + ";";
    ++serial;
    if (dup) {
        CHECK(st == AG4_ALREADY_EXISTS);
        ++counts.duplicates_refused;
        return;
    }
    REQUIRE(st == AG4_OK);
    REQUIRE(id > 0);
    Want w;
    w.id = w.item = id;
    w.type = type;
    w.description = (t.kind == Kind::Ape && description.empty()) ? "cover." + extension_of(c.format) : description;
    w.image = c.name;
    t.live.push_back(w);
    t.any_change = true;
    ++counts.adds;
}

// One random picture operation on the tag: an add (fresh or duplicate), a removal by the picture ID or by the item ID, or a replace (a removal and an add with
// the description, and in APE the type, of the removed picture: P19, it goes to the end).  A removed picture is not found a second time (P1, P3).
inline void picture_op(ag4_file* f, int64_t tag, TagPictures& t, std::mt19937& prng, int& serial, PicCounts& counts, std::string& trace) {
    const unsigned what = static_cast<unsigned>(prng() % 4);
    if (what == 0 || t.live.empty()) {
        int32_t type = static_cast<int32_t>(prng() % 21);
        std::string description = "p" + std::to_string(serial);
        if (prng() % 5 == 0 && !t.live.empty()) {   // a place a live picture holds
            const Want& w = t.live[prng() % t.live.size()];
            description = t.kind == Kind::Ape ? std::string() : w.description;
            type = w.type;
        } else if (t.kind == Kind::Ape && prng() % 3 == 0) {
            description.clear();   // cover.<ext>
        }
        add_one(f, tag, t, prng, serial, counts, trace, type, description);
        return;
    }
    const size_t at = prng() % t.live.size();
    const Want w = t.live[at];
    if (what == 1 || what == 2) {
        const bool by_item = what == 2;
        trace += std::string(by_item ? " remove_item" : " remove_picture") + " \"" + w.description + "\";";
        REQUIRE((by_item ? ag4_remove_item(f, w.item, nullptr) : ag4_remove_picture(f, w.id, nullptr)) == AG4_OK);
        CHECK(ag4_remove_picture(f, w.id, nullptr) == AG4_NOT_FOUND);
        CHECK(ag4_remove_item(f, w.item, nullptr) == AG4_NOT_FOUND);
        t.live.erase(t.live.begin() + static_cast<std::ptrdiff_t>(at));
        t.any_change = true;
        ++(by_item ? counts.removals_by_item : counts.removals_by_picture);
        return;
    }
    trace += " replace \"" + w.description + "\":";
    REQUIRE(ag4_remove_picture(f, w.id, nullptr) == AG4_OK);
    t.live.erase(t.live.begin() + static_cast<std::ptrdiff_t>(at));
    t.any_change = true;
    // an APE cover keeps its key (the type) and gets a fresh file name or the default; ID3v2 and FLAC keep the description
    const std::string description = t.kind == Kind::Ape ? (prng() % 2 == 0 ? std::string() : "r" + std::to_string(serial)) : w.description;
    add_one(f, tag, t, prng, serial, counts, trace, w.type, description);
    ++counts.replaces;
}

// An add the tag refuses (P5): AG4_UNSUPPORTED, and nothing changes.
inline void refused_add(ag4_file* f, int64_t tag, PicCounts& counts, std::string& trace) {
    const Bytes png = image("rgb.png");
    trace += " add_picture refused;";
    CHECK(ag4_add_picture(f, tag, 3, "x", reinterpret_cast<const uint8_t*>(png.data()), static_cast<int32_t>(png.size()), nullptr, nullptr) == AG4_UNSUPPORTED);
    ++counts.refused_tags;
}

using Built = std::vector<std::tuple<int32_t, std::string, std::string>>;

// The tag `tag` that writecheck::id3v2_tag built with `title` and `artist`, rebuilt with 0 to 2 APIC frames behind them (the same padding), the pictures noted
// in `built`.  The version is the tag's (byte 3 of its header).
inline Bytes with_random_apics(const Bytes& tag, const std::string& title, const std::string& artist, std::mt19937& prng, Built& built) {
    const int version = static_cast<int>(tag.at(3));
    std::vector<Bytes> frames;
    for (unsigned i = 0, n = static_cast<unsigned>(prng() % 3); i < n; ++i) {
        const ImageCase c = random_image(prng);
        const int32_t type = static_cast<int32_t>(prng() % 21);
        frames.push_back(apic_frame(version, mime_of(c.format), type, "f" + std::to_string(i), image(c.name)));
        built.emplace_back(type, "f" + std::to_string(i), c.name);
    }
    return frames.empty() ? tag : id3v2_tag_with(tag.size(), title, artist, version, frames);
}

// The wants of the pictures the model of a handle holds in the tag `tag` (before any change): `descriptions` and `images` are the files' pictures in their
// order, as the test built them; the IDs come from the handle.
inline TagPictures wants_of(ag4_file* f, int64_t tag, Kind kind, const std::vector<std::tuple<int32_t, std::string, std::string>>& built, int version = 3) {
    TagPictures t;
    t.kind = kind;
    t.version = version;
    std::vector<Pic> mine;
    for (Pic& p : read_pictures(f))
        if (p.tag == tag) mine.push_back(std::move(p));
    REQUIRE(mine.size() == built.size());
    for (size_t i = 0; i < built.size(); ++i) {
        Want w;
        w.id = mine[i].id;
        w.item = mine[i].item;
        w.type = std::get<0>(built[i]);
        w.description = std::get<1>(built[i]);
        w.image = std::get<2>(built[i]);
        REQUIRE(mine[i].type == w.type);
        REQUIRE(mine[i].description == w.description);
        t.live.push_back(w);
    }
    return t;
}

// The pictures of the tag `tag` of a handle read back as the expectation says: the type, the media type of P6 (an APE cover item holds none), the description,
// the bytes, and the format and size of cases.inc.  The ID3v2 and FLAC pictures in their order (new ones at the end, P7, P12), APE in any (a new tag is sorted
// by size, A6).
inline void check_tag_pictures(ag4_file* f, int64_t tag, const TagPictures& t) {
    std::vector<Pic> got;
    for (Pic& p : read_pictures(f))
        if (p.tag == tag) got.push_back(std::move(p));
    std::vector<Want> want = t.live;
    if (t.kind == Kind::Ape) {
        std::sort(got.begin(), got.end(), [](const Pic& a, const Pic& b) { return std::tie(a.type, a.description) < std::tie(b.type, b.description); });
        std::sort(want.begin(), want.end(), [](const Want& a, const Want& b) { return std::tie(a.type, a.description) < std::tie(b.type, b.description); });
    }
    REQUIRE(got.size() == want.size());
    for (size_t i = 0; i < got.size(); ++i) {
        INFO("picture " << i << " \"" << want[i].description << "\" " << want[i].image);
        const ImageCase c = image_case(want[i].image);
        CHECK(got[i].type == want[i].type);
        CHECK(got[i].mime == (t.kind == Kind::Ape ? std::string() : mime_of(c.format)));
        CHECK(got[i].description == want[i].description);
        CHECK(got[i].data == image(want[i].image));
        CHECK(got[i].format == c.format);
        CHECK(got[i].width == c.width);
        CHECK(got[i].height == c.height);
        CHECK(got[i].depth == c.depth);
    }
}

// The PICTURE block payloads the run must hold, built from the expectation by the builder (RFC 9639 8.8), in their order.
inline std::vector<Bytes> flac_payloads(const TagPictures& t) {
    std::vector<Bytes> out;
    for (const Want& w : t.live) out.push_back(flac_picture_block(w.type, w.description, w.image).payload);
    return out;
}

// Whether the handle holds changes: a save without any writes nothing and checks no limit.
inline bool has_changes(const ag4_file* f) {
    int32_t changed = 0;
    REQUIRE(ag4_has_changes(f, &changed) == AG4_OK);
    return changed != 0;
}

// A save that the options refuse (P15: the pictures after the changes above the save's MaxPicturesPerFile): AG4_LIMIT_EXCEEDED, nothing written.
inline ag4_status save_with_picture_limit(ag4_file* f, int64_t limit) {
    ag4_config* config = nullptr;
    REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(config, AG4_OPT_MAX_PICTURES_PER_FILE, limit, nullptr) == AG4_OK);
    ag4_call_options options{};
    options.struct_size = sizeof options;
    options.config = config;
    const ag4_status st = ag4_save_changes(f, &options, nullptr, nullptr);
    ag4_config_free(config);
    return st;
}

}  // namespace pictest
