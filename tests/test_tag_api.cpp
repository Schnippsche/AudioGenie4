// SPDX-License-Identifier: LGPL-2.1-or-later
// Tags and items through the ABI.  The file is built by hand from the ID3v2, APE and ID3v1 specifications; the expected values are the
// bytes the test put there.
#include "catch2/catch_amalgamated.hpp"

#include "support/id3v2_builder.hpp"
#include "support/memory_io.hpp"
#include "support/mpeg_builder.hpp"

#include <ag4/ag4.h>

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

struct Opened {
    MemoryStream stream;
    ag4_io io{};
    Handle h;
    explicit Opened(Bytes data, const ag4_config* config = nullptr) {
        stream.data = std::move(data);
        io = memory_io(stream, "mp3");
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.io = &io;
        o.config = config;
        REQUIRE(ag4_open(nullptr, &o, &h.file, nullptr) == AG4_OK);
    }
};

std::vector<int64_t> list(ag4_status (AG4_CALL *fn)(const ag4_file*, int64_t, int64_t*, int32_t, int32_t*, ag4_error**), const ag4_file* f, int64_t id) {
    int32_t count = 0;
    REQUIRE(fn(f, id, nullptr, 0, &count, nullptr) == AG4_OK);
    std::vector<int64_t> ids(static_cast<size_t>(count));
    REQUIRE(fn(f, id, ids.data(), count, &count, nullptr) == AG4_OK);
    return ids;
}

std::vector<int64_t> tags(const ag4_file* f) {
    int32_t count = 0;
    REQUIRE(ag4_list_tags(f, nullptr, 0, &count, nullptr) == AG4_OK);
    std::vector<int64_t> ids(static_cast<size_t>(count));
    REQUIRE(ag4_list_tags(f, ids.data(), count, &count, nullptr) == AG4_OK);
    return ids;
}

ag4_item_info item_info(const ag4_file* f, int64_t id) {
    ag4_item_info i{};
    i.struct_size = sizeof i;
    REQUIRE(ag4_get_item_info(f, id, &i, nullptr) == AG4_OK);
    return i;
}

std::string item_string(const ag4_file* f, int64_t id, int32_t which) {
    int32_t needed = 0;
    REQUIRE(ag4_get_item_string(f, id, which, nullptr, 0, &needed, nullptr) == AG4_OK);
    std::string s(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_item_string(f, id, which, s.data(), needed, &needed, nullptr) == AG4_OK);
    s.resize(static_cast<size_t>(needed) - 1);
    return s;
}

std::string item_text(const ag4_file* f, int64_t id, int32_t index) {
    int32_t needed = 0;
    REQUIRE(ag4_get_item_text(f, id, index, nullptr, 0, &needed, nullptr) == AG4_OK);
    std::string s(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_item_text(f, id, index, s.data(), needed, &needed, nullptr) == AG4_OK);
    s.resize(static_cast<size_t>(needed) - 1);
    return s;
}

Bytes value(const ag4_file* f, int64_t id, int32_t* type = nullptr) {
    int32_t needed = 0;
    REQUIRE(ag4_read_item_value(f, id, nullptr, nullptr, 0, &needed, type, nullptr) == AG4_OK);
    std::vector<uint8_t> buf(static_cast<size_t>(needed));
    REQUIRE(ag4_read_item_value(f, id, nullptr, buf.data(), needed, &needed, type, nullptr) == AG4_OK);
    Bytes out;
    for (uint8_t x : buf) out.push_back(static_cast<std::byte>(x));
    return out;
}

void put_le32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}

// An APE v2 tag with one text item and a footer only.
Bytes ape_tag(const std::string& key, const std::string& value) {
    Bytes body;
    put_le32(body, static_cast<uint32_t>(value.size()));
    put_le32(body, 0);
    mb::append(body, mb::text(key));
    body.push_back(std::byte{0});
    mb::append(body, mb::text(value));
    Bytes footer = mb::text("APETAGEX");
    put_le32(footer, 2000);
    put_le32(footer, static_cast<uint32_t>(body.size() + 32));
    put_le32(footer, 1);
    put_le32(footer, 0);
    footer.resize(footer.size() + 8, std::byte{0});
    return mb::cat({body, footer});
}

const Bytes kPriv = ib::b({0x01, 0xFF, 0xE0, 0x00, 0x7F});
const Bytes kImage = mb::cat({ib::b({0xFF, 0xD8, 0xFF, 0xE0}), mb::zeros(12)});
const Bytes kSylt = ib::b({0x00, 'e', 'n', 'g', 0x02, 0x01, 0x00, 'x', 0x00, 0x00, 0x00, 0x00, 0x10});

// ID3v2.4 with TIT2, COMM, PRIV, APIC, SYLT and a CHAP with a TIT2 subframe; APE; ID3v1.
Bytes sample_file() {
    Bytes frames = ib::frame("TIT2", ib::b({3, 'A', 0, 'B'}));
    ib::put(frames, ib::frame("COMM", mb::cat({ib::b({0}), mb::text("deu"), mb::text("Anm"), ib::b({0}), mb::text("Text")})));
    ib::put(frames, ib::frame("PRIV", mb::cat({mb::text("owner"), ib::b({0}), kPriv})));
    ib::put(frames, ib::frame("APIC", mb::cat({ib::b({0}), mb::text("image/jpeg"), ib::b({0, 3}), mb::text("Bild"), ib::b({0}), kImage})));
    ib::put(frames, ib::frame("SYLT", kSylt));
    const Bytes chap_data = mb::cat({mb::text("c1"), ib::b({0}), ib::be32(1000), ib::be32(2000), ib::be32(0xFFFFFFFF), ib::be32(0xFFFFFFFF),
                                     ib::frame("TIT2", ib::b({3, 'K'}))});
    ib::put(frames, ib::frame("CHAP", chap_data));
    return mb::cat({ib::tag_bytes(4, 0, frames, 16), mb::cbr(40, mb::FrameSpec{}), ape_tag("Title", "Ape"), mb::id3v1()});
}

}  // namespace

TEST_CASE("tags and items: the tags of a file and their info") {
    Opened o(sample_file());
    const ag4_file* f = o.h.file;
    const std::vector<int64_t> t = tags(f);
    REQUIRE(t.size() == 3);
    CHECK(t[0] == 1);   // the IDs count from 1 in file order
    ag4_tag_info info{};
    info.struct_size = sizeof info;
    REQUIRE(ag4_get_tag_info(f, t[0], &info, nullptr) == AG4_OK);
    CHECK(info.type == AG4_TAG_ID3V2_4);
    CHECK(info.position == AG4_TAG_POSITION_START);
    CHECK(info.version_major == 4);
    CHECK(info.item_count == 6);
    CHECK(info.picture_count == 1);
    CHECK(info.offset == 0);
    CHECK(info.damaged == 0);
    REQUIRE(ag4_get_tag_info(f, t[1], &info, nullptr) == AG4_OK);
    CHECK(info.type == AG4_TAG_APE2);
    CHECK(info.picture_count == 0);   // the picture belongs to the ID3v2 tag
    CHECK(info.position == AG4_TAG_POSITION_END);
    CHECK(info.item_count == 1);
    REQUIRE(ag4_get_tag_info(f, t[2], &info, nullptr) == AG4_OK);
    CHECK(info.type == AG4_TAG_ID3V1);
    CHECK(info.length == 128);
    CHECK(info.offset == static_cast<int64_t>(o.stream.data.size()) - 128);
}

TEST_CASE("tags and items: the items, their strings, texts and numbers") {
    Opened o(sample_file());
    const ag4_file* f = o.h.file;
    const int64_t tag = tags(f)[0];
    const std::vector<int64_t> items = list(ag4_list_items, f, tag);
    REQUIRE(items.size() == 6);
    CHECK(items[0] == tag + 1);

    const ag4_item_info title = item_info(f, items[0]);
    CHECK(title.kind == AG4_ITEM_TEXT);
    CHECK(title.encoding == AG4_ENCODING_UTF8);
    CHECK(title.text_count == 2);
    CHECK(title.tag_id == tag);
    CHECK(title.parent_id == 0);
    CHECK(title.raw_offset == 10);
    CHECK(title.raw_length == 10 + 4);
    CHECK(title.value_type == AG4_VALUE_RAW);
    CHECK(title.value_size == title.raw_length);   // a raw value is the item as it is stored
    CHECK(item_string(f, items[0], AG4_ITEM_KEY) == "TIT2");
    CHECK(item_text(f, items[0], 0) == "A");
    CHECK(item_text(f, items[0], 1) == "B");

    const ag4_item_info comm = item_info(f, items[1]);
    CHECK(comm.kind == AG4_ITEM_COMMENT);
    CHECK(comm.encoding == AG4_ENCODING_FALLBACK);
    CHECK(item_string(f, items[1], AG4_ITEM_LANGUAGE) == "deu");
    CHECK(item_string(f, items[1], AG4_ITEM_DESCRIPTION) == "Anm");
    CHECK(item_text(f, items[1], 0) == "Text");
    CHECK(item_string(f, items[1], AG4_ITEM_MIME).empty());

    CHECK(item_info(f, items[3]).kind == AG4_ITEM_PICTURE);
    CHECK(item_string(f, items[3], AG4_ITEM_MIME) == "image/jpeg");
    CHECK(item_info(f, items[4]).kind == AG4_ITEM_OPAQUE);
    CHECK(item_info(f, items[4]).encoding == 0);   // no text

    const ag4_item_info chap = item_info(f, items[5]);
    CHECK(chap.kind == AG4_ITEM_CHAPTER);
    CHECK(chap.number_count == 4);
    CHECK(chap.child_count == 1);
    int64_t n = 0;
    CHECK(ag4_get_item_number(f, items[5], 0, &n, nullptr) == AG4_OK);
    CHECK(n == 1000);
    CHECK(ag4_get_item_number(f, items[5], 3, &n, nullptr) == AG4_OK);
    CHECK(n == 0xFFFFFFFFll);
    CHECK(ag4_get_item_number(f, items[5], 4, &n, nullptr) == AG4_NOT_FOUND);
    CHECK(item_string(f, items[5], AG4_ITEM_DESCRIPTION) == "c1");
    const std::vector<int64_t> children = list(ag4_list_child_items, f, items[5]);
    REQUIRE(children.size() == 1);
    CHECK(item_info(f, children[0]).parent_id == items[5]);
    CHECK(item_text(f, children[0], 0) == "K");
    CHECK(list(ag4_list_child_items, f, items[0]).empty());
}

TEST_CASE("tags and items: the values, read from the file again") {
    Opened o(sample_file());
    const ag4_file* f = o.h.file;
    const std::vector<int64_t> items = list(ag4_list_items, f, tags(f)[0]);
    int32_t type = 0;
    CHECK(value(f, items[2], &type) == kPriv);   // PRIV: the data behind the owner
    CHECK(type == AG4_VALUE_BYTES);
    CHECK(item_info(f, items[2]).value_size == static_cast<int64_t>(kPriv.size()));
    CHECK(value(f, items[3]) == kImage);         // APIC: the image
    CHECK(value(f, items[4]) == kSylt);          // SYLT (opaque): its data
    const Bytes title = value(f, items[0], &type);   // a text item: as it is stored, header included
    CHECK(type == AG4_VALUE_RAW);
    CHECK(title == mb::cat({mb::text("TIT2"), ib::synchsafe(4), ib::b({0, 0, 3, 'A', 0, 'B'})}));
    // the APE text item and an ID3v1 field are values of their raw range
    const std::vector<int64_t> ape_items = list(ag4_list_items, f, tags(f)[1]);
    CHECK(item_text(f, ape_items[0], 0) == "Ape");
}

TEST_CASE("tags and items: values in a tag with whole-tag unsynchronisation and in a compressed frame") {
    {   // v2.3, the whole tag unsynchronised: the PRIV data FF E0 have a stuffed zero in the file
        const Bytes priv = mb::cat({mb::text("o"), ib::b({0}), kPriv});
        Bytes unsynced;
        for (size_t i = 0; i < priv.size(); ++i) {
            unsynced.push_back(priv[i]);
            if (priv[i] == std::byte{0xFF} && i + 1 < priv.size() && (priv[i + 1] == std::byte{0} || static_cast<unsigned>(priv[i + 1]) >= 0xE0))
                unsynced.push_back(std::byte{0});
        }
        Bytes frame = mb::text("PRIV");
        ib::put(frame, ib::be32(static_cast<uint32_t>(priv.size())));
        ib::put(frame, ib::b({0, 0}));
        ib::put(frame, unsynced);
        Opened o(mb::cat({ib::tag_bytes(3, 0x80, mb::cat({frame, mb::zeros(8)})), mb::cbr(40, mb::FrameSpec{})}));
        const std::vector<int64_t> items = list(ag4_list_items, o.h.file, tags(o.h.file)[0]);
        CHECK(item_info(o.h.file, items[0]).transform == AG4_TRANSFORM_UNSYNC);
        CHECK(value(o.h.file, items[0]) == kPriv);
    }
    {   // v2.4, GEOB compressed (data length indicator): the object of 516 zero bytes behind its fields
        const Bytes prefix = mb::cat({ib::b({0}), mb::text("a/b"), ib::b({0}), mb::text("f"), ib::b({0}), mb::text("d")});   // the zero of
        // zlib_of_zeros ends the description
        const size_t runs = 2;
        const Bytes stream = ib::zlib_of_zeros(prefix, runs);
        Opened o(mb::cat({ib::tag_bytes(4, 0, ib::frame("GEOB", mb::cat({ib::synchsafe(static_cast<uint32_t>(prefix.size() + 1 + runs * 258)), stream}), 0x0009)),
                          mb::cbr(40, mb::FrameSpec{})}));
        const std::vector<int64_t> items = list(ag4_list_items, o.h.file, tags(o.h.file)[0]);
        const ag4_item_info geob = item_info(o.h.file, items[0]);
        CHECK(geob.kind == AG4_ITEM_BINARY);
        CHECK(geob.transform == AG4_TRANSFORM_ZLIB);
        CHECK(geob.value_size == static_cast<int64_t>(runs * 258));
        CHECK(value(o.h.file, items[0]) == Bytes(runs * 258, std::byte{0}));
    }
}

TEST_CASE("tags and items: a compressed value beyond MaxDecompressedPerTag") {
    ag4_config* config = nullptr;
    REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(config, AG4_OPT_MAX_DECOMPRESSED_PER_TAG, 1024, nullptr) == AG4_OK);
    const Bytes prefix = mb::cat({mb::text("o")});
    const Bytes stream = ib::zlib_of_zeros(prefix, 10);   // 2,582 bytes decompressed
    Opened o(mb::cat({ib::tag_bytes(4, 0, ib::frame("PRIV", mb::cat({ib::synchsafe(2582), stream}), 0x0009)), mb::cbr(40, mb::FrameSpec{})}), config);
    ag4_config_free(config);
    const std::vector<int64_t> items = list(ag4_list_items, o.h.file, tags(o.h.file)[0]);
    CHECK(item_info(o.h.file, items[0]).kind == AG4_ITEM_OPAQUE);   // the analysis did not decompress it either
    int32_t needed = 0;
    CHECK(ag4_read_item_value(o.h.file, items[0], nullptr, nullptr, 0, &needed, nullptr, nullptr) == AG4_LIMIT_EXCEEDED);
}

TEST_CASE("tags and items: unknown IDs, the arguments, the buffers, a changed file") {
    Opened o(sample_file());
    const ag4_file* f = o.h.file;
    const int64_t tag = tags(f)[0];
    const int64_t item = list(ag4_list_items, f, tag)[0];
    ag4_item_info info{};
    info.struct_size = sizeof info;
    CHECK(ag4_get_item_info(f, tag, &info, nullptr) == AG4_NOT_FOUND);   // a tag ID is no item
    CHECK(ag4_get_item_info(f, 0, &info, nullptr) == AG4_NOT_FOUND);
    CHECK(ag4_get_item_info(f, 1000000, &info, nullptr) == AG4_NOT_FOUND);
    CHECK(ag4_get_item_info(f, -5, &info, nullptr) == AG4_NOT_FOUND);
    // every ID up to well behind the last one (a picture): a lookup never reads behind the index
    for (int64_t id = 1; id < 64; ++id) (void)ag4_get_item_info(f, id, &info, nullptr);
    ag4_tag_info tinfo{};
    tinfo.struct_size = sizeof tinfo;
    CHECK(ag4_get_tag_info(f, item, &tinfo, nullptr) == AG4_NOT_FOUND);
    info.struct_size = sizeof info - 1;
    CHECK(ag4_get_item_info(f, item, &info, nullptr) == AG4_INVALID_ARGUMENT);
    tinfo.struct_size = sizeof tinfo - 1;
    CHECK(ag4_get_tag_info(f, tag, &tinfo, nullptr) == AG4_INVALID_ARGUMENT);
    int32_t needed = 0, count = 0;
    CHECK(ag4_get_item_string(f, item, 0, nullptr, 0, &needed, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_get_item_string(f, item, 5, nullptr, 0, &needed, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_get_item_text(f, item, 2, nullptr, 0, &needed, nullptr) == AG4_NOT_FOUND);
    CHECK(ag4_get_item_text(f, item, -1, nullptr, 0, &needed, nullptr) == AG4_NOT_FOUND);
    int64_t ids[5] = {42, 42, 42, 42, 42};
    CHECK(ag4_list_items(f, tag, ids, 5, &count, nullptr) == AG4_BUFFER_TOO_SMALL);   // six items, one place short
    CHECK(count == 6);
    CHECK(ids[0] == 42);
    CHECK(ag4_list_tags(f, ids, -1, &count, nullptr) == AG4_INVALID_ARGUMENT);
    std::vector<uint8_t> small(kPriv.size() - 1, 0xAB);
    const int64_t priv = list(ag4_list_items, f, tag)[2];
    CHECK(ag4_read_item_value(f, priv, nullptr, small.data(), static_cast<int32_t>(small.size()), &needed, nullptr, nullptr) == AG4_BUFFER_TOO_SMALL);
    CHECK(needed == static_cast<int32_t>(kPriv.size()));
    CHECK(small == std::vector<uint8_t>(kPriv.size() - 1, 0xAB));
    o.stream.data.back() = std::byte{'X'};   // a byte of the ID3v1 tag: the content sample sees it
    CHECK(ag4_read_item_value(f, priv, nullptr, nullptr, 0, &needed, nullptr, nullptr) == AG4_FILE_CHANGED);
}

TEST_CASE("ag4_decode_text: the encodings of the tags") {
    auto decode = [](std::vector<uint8_t> bytes, int32_t encoding) {
        int32_t needed = 0;
        const ag4_status s = ag4_decode_text(bytes.data(), static_cast<int32_t>(bytes.size()), encoding, nullptr, 0, &needed, nullptr);
        if (s != AG4_OK) return "<" + std::to_string(s) + ">";
        std::string out(static_cast<size_t>(needed), '\0');
        REQUIRE(ag4_decode_text(bytes.data(), static_cast<int32_t>(bytes.size()), encoding, out.data(), needed, &needed, nullptr) == AG4_OK);
        out.resize(static_cast<size_t>(needed) - 1);
        return out;
    };
    CHECK(decode({0x80, 'x'}, AG4_ENCODING_LATIN1) == "\xC2\x80x");
    CHECK(decode({0x80, 'x'}, AG4_ENCODING_WINDOWS1252) == "\xE2\x82\xACx");
    CHECK(decode({0x80, 'x'}, AG4_ENCODING_FALLBACK) == "\xE2\x82\xACx");
    CHECK(decode({0xFF, 0xFE, 'A', 0}, AG4_ENCODING_UTF16) == "A");
    CHECK(decode({0, 'A', 0, 'B'}, AG4_ENCODING_UTF16BE) == "AB");
    CHECK(decode({0xC3, 0xA4}, AG4_ENCODING_UTF8) == "\xC3\xA4");
    CHECK(decode({0xFF}, AG4_ENCODING_UTF8) == "\xEF\xBF\xBD");
    CHECK(decode({}, AG4_ENCODING_UTF8).empty());
    CHECK(decode({'a'}, 0) == "<" + std::to_string(AG4_INVALID_ARGUMENT) + ">");
    CHECK(decode({'a'}, AG4_ENCODING_FALLBACK + 1) == "<" + std::to_string(AG4_INVALID_ARGUMENT) + ">");
    int32_t needed = 0;
    CHECK(ag4_decode_text(nullptr, 3, AG4_ENCODING_UTF8, nullptr, 0, &needed, nullptr) == AG4_INVALID_ARGUMENT);
    const uint8_t one = 'a';
    CHECK(ag4_decode_text(&one, -1, AG4_ENCODING_UTF8, nullptr, 0, &needed, nullptr) == AG4_INVALID_ARGUMENT);
}
