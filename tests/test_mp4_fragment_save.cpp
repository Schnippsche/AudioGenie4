// SPDX-License-Identifier: LGPL-2.1-or-later
// Step 8c, Task 5: fragmented MP4 files through the C API.  The file cases of the reference run in test_mp4_other_save.cpp; here the calls that no vector holds:
// every kind of a new tag, the tags around the boxes, the messages, the refusals.
#include "catch2/catch_amalgamated.hpp"

#include "session/file.hpp"
#include "support/mp4_vectors.hpp"
#include "support/tag_save.hpp"
#include "support/write_checks.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <array>
#include <set>
#include <string>
#include <vector>

namespace {

namespace mv = testsupport::mp4v;
using namespace tagsave;

const std::string kManifest = "a streaming manifest that names byte ranges of this file has to be made again";
const std::string kBehind = "other programs may not find a tag behind the boxes of an MP4 file";
const std::string kIndexAtEnd = ", and programs that look for the index of the fragments (mfra) at the end of the file do not find it";

// The file of a layout of the reference ("explicit", "sidx_front", ...).
const Bytes& layout(const char* wanted) {   // no std::string: gcc 13 warns about the temporary
    const std::string name = wanted;
    for (const mv::FileCase8b& c : mv::vectors_8c().files)
        if (c.name == name + "/new_tag" || c.name == name + "/grow") return mv::vectors_8c().inputs.at(c.input);
    throw std::runtime_error("no layout " + name);
}
bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

uint32_t get32(const Bytes& b, size_t at) {
    uint32_t v = 0;
    for (size_t i = 0; i < 4; ++i) v = v << 8 | static_cast<uint8_t>(b.at(at + i));
    return v;
}
size_t box_at(const Bytes& b, const std::string& type, size_t n = 0) {   // by the four letters
    for (size_t i = 4; i + 4 <= b.size(); ++i)
        if (std::equal(type.begin(), type.end(), b.begin() + static_cast<std::ptrdiff_t>(i), [](char x, std::byte y) { return static_cast<std::byte>(x) == y; }) && n-- == 0) return i - 4;
    throw std::runtime_error("no box " + type);
}

std::array<uint8_t, 16> digest(const Bytes& bytes) {
    const TagFile f(bytes, "sound.mp4");
    std::array<uint8_t, 16> out{};
    int32_t scheme = 0;
    REQUIRE(ag4_audio_digest(f.h.file, AG4_DIGEST_MD5, nullptr, out.data(), 16, &scheme, nullptr) == AG4_OK);
    return out;
}
ag4_status add(const Handle& h, int32_t type, int64_t& id, std::string* message = nullptr) {
    ag4_error* e = nullptr;
    const ag4_status s = ag4_add_tag(h.file, type, &id, &e);
    if (e != nullptr) {
        const std::string text = message_of(e);
        if (message != nullptr) *message = text;
    }
    return s;
}
int64_t added(const Handle& h, int32_t type) {
    int64_t id = 0;
    std::string message;
    const ag4_status s = add(h, type, id, &message);
    INFO(message);
    REQUIRE(s == AG4_OK);
    return id;
}
void fill(const Handle& h, int64_t id, int32_t type, const std::string& text) {
    if (type == AG4_TAG_MP4_MDTA) REQUIRE(ag4_set_item_text(h.file, id, "com.apple.quicktime.title", nullptr, nullptr, text.c_str(), nullptr, nullptr) == AG4_OK);
    else REQUIRE(ag4_set_tag_field(h.file, id, AG4_FIELD_TITLE, text.c_str(), nullptr) == AG4_OK);
}

// The positions of the boxes the fields of the fragments name, read from the file: every `tfra` entry of version 0 with fields of a byte each names a `moof`.
void index_names_fragments(const Bytes& b) {
    const size_t tfra = box_at(b, "tfra");
    REQUIRE(get32(b, tfra + 8) == 0);
    REQUIRE(get32(b, tfra + 16) == 0);
    const uint32_t n = get32(b, tfra + 20);
    REQUIRE(n > 0);
    for (uint32_t i = 0; i < n; ++i) CHECK(box_at(b, "moof", i) == get32(b, tfra + 24 + 11 * i + 4));
}

const std::vector<std::string> kLayouts = {"explicit", "moof_base", "implicit", "base_zero", "base_no_offset", "two_sides_front_first", "two_sides_behind_first", "moov_samples",
                                           "data_in_front", "saio_v0", "saio_v1", "sidx_front", "sidx_front_v1", "sidx_behind", "sidx_behind_v1", "sidx_chain", "meta_between", "ssix"};

}  // namespace

TEST_CASE("mp4 fragments: every kind of a new tag, and its removal, leaves the sound as it was", "[mp4-write][api][fragments]") {
    for (const std::string& name : kLayouts) {
        const Bytes& b = layout(name.c_str());
        const auto sound = digest(b);
        for (const int32_t type : {AG4_TAG_MP4_ILST, AG4_TAG_MP4_UDTA, AG4_TAG_3GPP_ASSET, AG4_TAG_MP4_MDTA, AG4_TAG_ID3V2_IN_CONTAINER, AG4_TAG_ID3V2_4, AG4_TAG_APE2}) {
            INFO(name << ", the tag type " << type);
            const TagFile f(b, "song.mp4");
            if (tag_of(f.h, {type}) != 0) continue;
            int64_t id = 0;
            if (add(f.h, type, id) == AG4_UNSUPPORTED) continue;   // moov/meta holds one kind only
            fill(f.h, id, type, "a new title");
            REQUIRE(AG4_SUCCEEDED(save(f.h)));
            const Bytes now = f.contents();
            CHECK(now.size() > b.size());
            CHECK(digest(now) == sound);
            const TagFile again(now, "song.mp4");
            const int64_t there = tag_of(again.h, {type});
            REQUIRE(there != 0);
            CHECK(tag_field(again.h, there, AG4_FIELD_TITLE) == "a new title");
            REQUIRE(ag4_remove_tag(again.h.file, there, nullptr) == AG4_OK);
            REQUIRE(AG4_SUCCEEDED(save(again.h)));
            CHECK(tag_of(again.h, {type}) == 0);
            CHECK(digest(again.contents()) == sound);
        }
    }
}

TEST_CASE("mp4 fragments: a recording takes a long title, its index names the fragments", "[mp4-write][api][fragments]") {   // Focus 1
    const Bytes& b = layout("explicit");
    index_names_fragments(b);
    const TagFile f(b, "song.mp4");
    fill(f.h, added(f.h, AG4_TAG_MP4_UDTA), AG4_TAG_MP4_UDTA, std::string(5000, 't'));
    ag4_save_report report{};
    report.struct_size = sizeof report;
    REQUIRE(AG4_SUCCEEDED(save(f.h, 0, &report)));
    CHECK(report.strategy == AG4_SAVE_REBUILD);
    const Bytes now = f.contents();
    index_names_fragments(now);
    CHECK(get32(now, now.size() - 4) == now.size() - box_at(now, "mfra"));
    for (size_t i = 0; i < 2; ++i) CHECK(get32(now, box_at(now, "tfhd", 2 * i) + 20) == box_at(now, "moof", i));   // the explicit base
    CHECK_FALSE(has(messages(f.h), kManifest));   // no sidx in it
}

TEST_CASE("mp4 fragments: an ID3v2 tag in front comes and goes", "[mp4-write][api][fragments][outer]") {   // Focus 5
    for (const std::string& name : kLayouts) {
        INFO(name);
        const Bytes& b = layout(name.c_str());
        const TagFile f(b, "song.mp4");
        fill(f.h, added(f.h, AG4_TAG_ID3V2_4), AG4_TAG_ID3V2_4, "front");
        REQUIRE(AG4_SUCCEEDED(save(f.h)));
        CHECK(has(messages(f.h), "many programs do not open an MP4 file with an ID3v2 tag in front of its boxes"));
        CHECK(has(messages(f.h), kManifest) == (name.starts_with("sidx") || name == "meta_between" || name == "ssix"));
        const Bytes tagged = f.contents();
        CHECK(digest(tagged) == digest(b));
        REQUIRE(ag4_remove_tag(f.h.file, id3v2_of(f.h), nullptr) == AG4_OK);
        REQUIRE(AG4_SUCCEEDED(save(f.h)));
        CHECK((f.contents() == b));   // every position is that of the beginning
    }
}

TEST_CASE("mp4 fragments: a tag behind the index of the fragments says who does not find it", "[mp4-write][api][fragments][outer]") {   // S46
    for (const int32_t type : {AG4_TAG_APE2, AG4_TAG_ID3V1}) {
        for (const std::string& name : {std::string("explicit"), std::string("base_no_offset")}) {   // with mfra, without it
            INFO(name << ", the tag type " << type);
            const TagFile f(layout(name.c_str()), "song.mp4");
            fill(f.h, added(f.h, type), type, "behind");
            REQUIRE(AG4_SUCCEEDED(save(f.h)));
            CHECK(has(messages(f.h), kBehind));
            CHECK(has(messages(f.h), kBehind + kIndexAtEnd) == (name == "explicit"));
            CHECK_FALSE(has(messages(f.h), kManifest));   // no box moves
        }
    }
}

TEST_CASE("mp4 fragments: a recording that breaks off in the last box is written", "[mp4-write][api][fragments]") {   // found by the roundtrip, 2026-12-26
    const Bytes& whole = layout("explicit");
    for (const char* last : {"moof", "mfra", "mdat"}) {
        const size_t at = box_at(whole, last, std::string(last) == "mfra" ? 0 : 1);
        for (const size_t left : {size_t{12}, size_t{30}, size_t{50}, size_t{70}}) {
            INFO(last << ", " << left << " bytes of it");
            const Bytes b(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(at + left));
            const TagFile f(b, "song.mp4");
            int64_t id = 0;
            REQUIRE(add(f.h, AG4_TAG_MP4_UDTA, id) == AG4_OK);
            fill(f.h, id, AG4_TAG_MP4_UDTA, "broken off");
            const ag4_status s = save(f.h);
            if (std::string(last) == "mdat" && left < 48) {   // the sound of a whole `moof` is missing: it cannot be located (S16)
                CHECK(s == AG4_INVALID_STRUCTURE);
                continue;
            }
            REQUIRE(AG4_SUCCEEDED(s));
            const Bytes now = f.contents();
            CHECK(digest(now) == digest(b));
            CHECK(Bytes(now.end() - static_cast<std::ptrdiff_t>(left), now.end()) == Bytes(b.end() - static_cast<std::ptrdiff_t>(left), b.end()));
        }
    }
}

TEST_CASE("mp4 fragments: what stays refused leaves the file as it was", "[mp4-write][api][fragments]") {
    const auto refused = [](const Bytes& b, int32_t strategy, ag4_status expected) {
        const TagFile f(b, "song.mp4");
        int64_t id = 0;
        std::string message;
        ag4_status s = add(f.h, AG4_TAG_MP4_UDTA, id, &message);
        INFO(message);
        if (s == AG4_OK) s = ag4_set_tag_field(f.h.file, id, AG4_FIELD_TITLE, std::string(3000, 't').c_str(), nullptr);
        if (s == AG4_OK) s = save(f.h, strategy);
        CHECK(s == expected);
        CHECK((f.contents() == b));
    };
    refused(layout("explicit"), AG4_WRITE_IN_PLACE_ONLY, AG4_UNSUPPORTED);
    refused(layout("saio_version"), 0, AG4_UNSUPPORTED);
    refused(layout("run_outside"), 0, AG4_INVALID_STRUCTURE);   // the sound cannot be located: the reader says so before a layout is made (S16)
    // an initialization segment alone: the boxes up to the end of moov
    const Bytes& whole = layout("explicit");
    const size_t moov = box_at(whole, "moov");
    refused(Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(moov + get32(whole, moov))), 0, AG4_UNSUPPORTED);
}
