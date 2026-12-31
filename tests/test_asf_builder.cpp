// SPDX-License-Identifier: LGPL-2.1-or-later
// The synthetic ASF builder against the ASF specification (revision 01.20.03) and hand-computed layouts.  The hidden export test writes a set of
// files for tools/check/asf_reference.py --selftest, which reads them with the independent Python reference, ffprobe, FFmpeg and mutagen (the
// builder is not proven by the library).
#include "catch2/catch_amalgamated.hpp"

#include "support/asf_builder.hpp"
#include "support/matrix.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace ab = testsupport::asfb;
namespace fs = std::filesystem;

namespace {

ab::Bytes bytes_of(std::initializer_list<int> v) {
    ab::Bytes b;
    for (int x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}

uint64_t le(const ab::Bytes& b, uint64_t at, int n) {
    uint64_t v = 0;
    for (int i = n - 1; i >= 0; --i) v = (v << 8) | static_cast<uint8_t>(b[static_cast<size_t>(at) + static_cast<size_t>(i)]);
    return v;
}

}  // namespace

TEST_CASE("asf builder: a GUID is stored as a Windows GUID") {
    // ASF_Header_Object 75B22630-668E-11CF-A6D9-00AA0062CE6C (specification 10.1); the bytes are those of every real ASF file
    CHECK(ab::guid(ab::id::kHeader) == bytes_of({0x30, 0x26, 0xB2, 0x75, 0x8E, 0x66, 0xCF, 0x11, 0xA6, 0xD9, 0x00, 0xAA, 0x00, 0x62, 0xCE, 0x6C}));
    // ASF_Data_Object 75B22636-...: only Data1 differs
    CHECK(ab::guid(ab::id::kData) == bytes_of({0x36, 0x26, 0xB2, 0x75, 0x8E, 0x66, 0xCF, 0x11, 0xA6, 0xD9, 0x00, 0xAA, 0x00, 0x62, 0xCE, 0x6C}));
    // ASF_Extended_Content_Description_Object D2D0A440-E307-11D2-97F0-00A0C95EA850: Data2 and Data3 reversed too
    CHECK(ab::guid(ab::id::kExtendedContentDescription) ==
          bytes_of({0x40, 0xA4, 0xD0, 0xD2, 0x07, 0xE3, 0xD2, 0x11, 0x97, 0xF0, 0x00, 0xA0, 0xC9, 0x5E, 0xA8, 0x50}));
    CHECK_THROWS(ab::guid("75B22630-668E-11CF-A6D9-00AA0062CE6"));
}

TEST_CASE("asf builder: text is UTF-16LE with a terminating NUL") {
    CHECK(ab::wstr("A") == bytes_of({0x41, 0x00, 0x00, 0x00}));
    CHECK(ab::wstr("A", false) == bytes_of({0x41, 0x00}));
    CHECK(ab::wstr("\xE2\x82\xAC") == bytes_of({0xAC, 0x20, 0x00, 0x00}));                                  // U+20AC
    CHECK(ab::wstr("\xF0\x9F\x98\x80") == bytes_of({0x3D, 0xD8, 0x00, 0xDE, 0x00, 0x00}));                 // U+1F600: D83D DE00
    CHECK(ab::wstr("").size() == 2);
}

TEST_CASE("asf builder: an object is GUID, 64-bit size including the 24 header bytes, payload") {
    const ab::Bytes o = ab::object(ab::id::kPadding, ab::Bytes(5, std::byte{0}));
    REQUIRE(o.size() == 29);
    CHECK(le(o, 16, 8) == 29);
    CHECK(ab::Bytes(o.begin(), o.begin() + 16) == ab::guid(ab::id::kPadding));
}

TEST_CASE("asf builder: the Content Description Object has five byte lengths and then the strings") {
    const ab::Bytes o = ab::content_description("T", "AB", "", "D", "");
    // lengths: "T"+NUL = 4, "AB"+NUL = 6, 0, 4, 0
    CHECK(le(o, 24, 2) == 4);
    CHECK(le(o, 26, 2) == 6);
    CHECK(le(o, 28, 2) == 0);
    CHECK(le(o, 30, 2) == 4);
    CHECK(le(o, 32, 2) == 0);
    CHECK(o.size() == 24 + 10 + 4 + 6 + 4);
    CHECK(le(o, 16, 8) == o.size());
    CHECK(ab::Bytes(o.begin() + 34, o.begin() + 38) == ab::wstr("T"));
    // without terminating NULs
    const ab::Bytes n = ab::content_description("T", "", "", "", "", false);
    CHECK(le(n, 24, 2) == 2);
}

TEST_CASE("asf builder: the Extended Content Description Object writes BOOL in 32 bits, the Metadata objects in 16") {
    const ab::Bytes e = ab::extended_content({ab::bool_attr("B", true), ab::dword_attr("D", 0x01020304), ab::qword_attr("Q", 1ull << 40),
                                              ab::word_attr("W", 0x0506), ab::string_attr("S", "x"), ab::bytes_attr("Y", {std::byte{9}})});
    CHECK(le(e, 24, 2) == 6);   // the descriptor count
    // the first descriptor: name length 4 ("B"+NUL), the name, type 2, value length 4, value 1
    CHECK(le(e, 26, 2) == 4);
    CHECK(le(e, 26 + 2 + 4, 2) == 2);        // BOOL
    CHECK(le(e, 26 + 2 + 4 + 2, 2) == 4);    // 32 bits
    CHECK(le(e, 26 + 2 + 4 + 4, 4) == 1);
    const ab::Bytes m = ab::metadata({ab::bool_attr("B", true)});
    // count, then reserved 0, stream 0, name length 4, type 2, data length 4 (a DWORD), name, data: 2 bytes
    CHECK(le(m, 24, 2) == 1);
    CHECK(le(m, 26, 2) == 0);                // reserved
    CHECK(le(m, 28, 2) == 0);                // stream
    CHECK(le(m, 30, 2) == 4);                // name length
    CHECK(le(m, 32, 2) == 2);                // BOOL
    CHECK(le(m, 34, 4) == 2);                // 16 bits
    CHECK(m.size() == 24 + 2 + 12 + 4 + 2);
}

TEST_CASE("asf builder: the Metadata Library record has the language index where the Metadata record has the reserved field") {
    ab::Attr a = ab::string_attr("N", "v");
    a.stream = 3;
    a.language = 2;
    const ab::Bytes lib = ab::metadata_library({a});
    CHECK(le(lib, 26, 2) == 2);   // the language list index
    CHECK(le(lib, 28, 2) == 3);   // the stream number
    const ab::Bytes met = ab::metadata({a});
    CHECK(le(met, 26, 2) == 0);   // reserved: always 0
    CHECK(le(met, 28, 2) == 3);
    const ab::Bytes g = ab::metadata_library({ab::guid_attr("G", ab::id::kHeader)});
    CHECK(le(g, 32, 2) == 6);     // GUID
    CHECK(le(g, 34, 4) == 16);
}

TEST_CASE("asf builder: a WM/Picture value is type, size, two terminated strings, data") {
    const ab::Bytes data = bytes_of({1, 2, 3});
    const ab::Bytes v = ab::picture_value(3, "image/png", "d", data);
    CHECK(v[0] == std::byte{3});
    CHECK(le(v, 1, 4) == 3);
    const size_t mime = 5;
    CHECK(ab::Bytes(v.begin() + mime, v.begin() + mime + 20) == ab::wstr("image/png"));   // 9 characters + NUL
    CHECK(v.size() == 1 + 4 + 20 + 4 + 3);
    CHECK(ab::Bytes(v.end() - 3, v.end()) == data);
}

TEST_CASE("asf builder: a file has the structure of specification 2") {
    ab::FileSpec spec;
    const ab::Built b = ab::build(spec);
    CHECK(ab::Bytes(b.bytes.begin(), b.bytes.begin() + 16) == ab::guid(ab::id::kHeader));
    CHECK(le(b.bytes, 16, 8) == b.header_size);
    CHECK(le(b.bytes, 28, 1) == 1);   // reserved1
    CHECK(le(b.bytes, 29, 1) == 2);   // reserved2
    // the Data Object follows the header, its size is 50 + packets, the packets are whole
    CHECK(ab::Bytes(b.bytes.begin() + static_cast<std::ptrdiff_t>(b.data_offset), b.bytes.begin() + static_cast<std::ptrdiff_t>(b.data_offset) + 16) ==
          ab::guid(ab::id::kData));
    CHECK(le(b.bytes, b.data_offset + 16, 8) == b.data_size);
    CHECK(b.data_size == 50 + b.packet_count * spec.packet_size);
    CHECK(le(b.bytes, b.data_offset + 40, 8) == b.packet_count);   // Total Data Packets
    CHECK(le(b.bytes, b.data_offset + 48, 2) == 0x0101);
    // the Simple Index Object is last
    CHECK(b.bytes.size() > b.data_offset + b.data_size);
    CHECK(ab::Bytes(b.bytes.begin() + static_cast<std::ptrdiff_t>(b.data_offset + b.data_size),
                    b.bytes.begin() + static_cast<std::ptrdiff_t>(b.data_offset + b.data_size) + 16) == ab::guid(ab::id::kSimpleIndex));
    // File Properties: the first child; its file size is the size of the file, its packet count the count
    const size_t fp = 30;
    CHECK(ab::Bytes(b.bytes.begin() + fp, b.bytes.begin() + fp + 16) == ab::guid(ab::id::kFileProperties));
    CHECK(le(b.bytes, fp + 24 + 16, 8) == b.bytes.size());
    CHECK(le(b.bytes, fp + 24 + 16 + 16, 8) == b.packet_count);
    CHECK(le(b.bytes, fp + 24 + 16 + 24, 8) == (b.duration_ms + spec.preroll_ms) * 10000ull);   // play duration, 100 ns
    CHECK(le(b.bytes, fp + 24 + 16 + 40, 8) == spec.preroll_ms);                                 // preroll, ms
    CHECK(le(b.bytes, fp + 24 + 16 + 48, 4) == 2);                                               // seekable
    CHECK(le(b.bytes, fp + 24 + 16 + 52, 4) == spec.packet_size);
    CHECK(le(b.bytes, fp + 24 + 16 + 56, 4) == spec.packet_size);
}

TEST_CASE("asf builder: every packet is exactly the packet size, with accurate padding") {
    for (const bool multiple : {false, true}) {
        for (const bool error_correction : {false, true}) {
            for (const uint32_t psize : {600u, 3200u, 65000u}) {
                ab::FileSpec spec;
                spec.multiple_payloads = multiple;
                spec.error_correction = error_correction;
                spec.packet_size = psize;
                const ab::Built b = ab::build(spec);
                const size_t first = static_cast<size_t>(b.data_offset) + 50;
                for (uint64_t i = 0; i < b.packet_count; ++i) {
                    const size_t p = first + static_cast<size_t>(i) * psize;
                    size_t q = p;
                    if (error_correction) {
                        CHECK(le(b.bytes, q, 1) == 0x82);
                        q += 3;
                    }
                    const uint64_t ltf = le(b.bytes, q, 1);
                    CHECK((ltf & 1) == (multiple ? 1u : 0u));
                    CHECK(le(b.bytes, q + 1, 1) == 0x5D);
                }
                // the sum of the media bytes in the payloads is the sum of the objects: the payload lengths are checked by the reference
                CHECK(b.data_size == 50 + b.packet_count * psize);
                CHECK(b.media_bytes == 40u * spec.audio.block_align * 2u);
            }
        }
    }
}

TEST_CASE("asf builder: a packet size that cannot hold one payload is refused") {
    ab::FileSpec spec;
    spec.packet_size = 20;
    CHECK_THROWS(ab::build(spec));
}

TEST_CASE("asf builder: the broadcast file and the unfinished recording") {
    ab::FileSpec spec;
    spec.broadcast = true;
    const ab::Built b = ab::build(spec);
    CHECK((le(b.bytes, 30 + 24 + 16 + 48, 4) & 1) == 1);   // the Broadcast flag
    CHECK(le(b.bytes, 30 + 24 + 16, 8) == 0);               // the file size is invalid with the Broadcast flag
    CHECK(le(b.bytes, 30 + 24 + 16 + 16, 8) == 0xFFFFFFFFull);   // and so is the packet count
    const ab::Bytes u = ab::unfinished_recording(b);
    CHECK(le(u, b.data_offset + 16, 8) == 50);
    CHECK(u.size() == b.bytes.size());
}

namespace {

struct Entry {
    std::string name;
    uint64_t file_size = 0;
    uint64_t packets = 0;
    uint64_t media_objects = 0;
    unsigned pictures = 0;
    unsigned streams = 1;
    bool expect_problems = false;
    std::vector<std::string> tags;   // JSON objects {"kind","key","value"}
};

std::string json_escape(const std::string& s) {
    std::string out;
    for (const unsigned char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\u%04x", c);
            out += buf;
        } else {
            out += static_cast<char>(c);
        }
    }
    return out;
}

std::string tag_json(const char* kind, const std::string& key, const std::string& value, bool string_value) {
    return std::string("{\"kind\": \"") + kind + "\", \"key\": \"" + json_escape(key) + "\", \"value\": " + (string_value ? "\"" + json_escape(value) + "\"" : value) + "}";
}

}  // namespace

TEST_CASE("export ASF files for the reference, ffprobe, ffmpeg and mutagen self-check", "[.asf-builder-export]") {
    const std::string dir = testsupport::env_var("AG4_EXPORT_DIR");
    if (dir.empty()) {
        WARN("AG4_EXPORT_DIR is not set: nothing exported");
        return;
    }
    fs::create_directories(dir);
    std::vector<Entry> entries;
    const auto write = [&](const std::string& name, const ab::Bytes& bytes, Entry e, const ab::Built& b) {
        std::ofstream out(fs::path(dir) / name, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        REQUIRE(out.good());
        e.name = name;
        e.file_size = bytes.size();
        e.packets = b.packet_count;
        entries.push_back(std::move(e));
    };
    const auto put = [&](const std::string& name, const ab::FileSpec& spec, Entry e = {}) {
        const ab::Built b = ab::build(spec);
        e.media_objects = spec.media_objects.empty() ? 40 : spec.media_objects.size();
        write(name, b.bytes, std::move(e), b);
    };
    const auto content_tags = [](const ab::FileSpec& s) {
        std::vector<std::string> t;
        t.push_back(tag_json("content", "Title", s.title, true));
        t.push_back(tag_json("content", "Author", s.author, true));
        t.push_back(tag_json("content", "Copyright", s.copyright, true));
        t.push_back(tag_json("content", "Description", s.description, true));
        t.push_back(tag_json("content", "Rating", s.rating, true));
        return t;
    };

    // ---- the plain file and the audio formats
    put("plain.wma", ab::FileSpec{});
    {
        ab::FileSpec s;
        s.audio.channels = 1;
        s.audio.sample_rate = 22050;
        s.audio.avg_bytes_per_second = 8000;
        s.audio.block_align = 1115;
        put("mono_22050.wma", s);
        s = ab::FileSpec{};
        s.audio.format_tag = 0x0162;   // WMA Pro
        s.audio.channels = 6;
        s.audio.sample_rate = 48000;
        s.audio.bits_per_sample = 24;
        s.audio.wma_tail = false;
        s.audio.spread = false;
        // 18 bytes as the WMA Pro codec reads them: bits per sample (2), channel mask (4), zeros (8), encode options (2), zeros (2)
        s.audio.extra = bytes_of({0x18, 0x00, 0x3F, 0x00, 0x00, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0x01, 0x00, 0x00, 0x00});
        put("wmapro_6ch.wma", s);
        s = ab::FileSpec{};
        s.audio.spread = false;
        put("no_error_correction.wma", s);
    }
    // ---- the file the ABI callers build byte by byte (tests/abi): mono, 8,000 Hz, four media objects of 100 zero bytes, one per packet of 128 bytes,
    // preroll 0, 100 ms per object (3,200 samples), Title and Author, no index
    {
        ab::FileSpec s;
        s.audio.channels = 1;
        s.audio.sample_rate = 8000;
        s.audio.avg_bytes_per_second = 2000;
        s.audio.block_align = 100;
        s.audio.spread = false;
        s.preroll_ms = 0;
        s.object_ms = 100;
        s.packet_size = 128;
        s.simple_index = false;
        s.title = "Title";
        s.author = "Artist";
        s.media_objects.assign(4, ab::Bytes(100, std::byte{0}));
        Entry e;
        e.tags = content_tags(s);
        put("abi_caller.wma", s, e);
    }
    // ---- the tags
    {
        ab::FileSpec s;
        s.title = "Title \xC3\xA4\xE2\x82\xAC";
        s.author = "Artist";
        s.copyright = "(c) me";
        s.description = "A comment";
        s.rating = "5";
        Entry e;
        e.tags = content_tags(s);
        put("content_description.wma", s, e);

        s.extended = {ab::string_attr("WM/AlbumTitle", "Album"), ab::string_attr("WM/Year", "2020"), ab::string_attr("WM/TrackNumber", "7"),
                      ab::string_attr("WM/Genre", "Rock"), ab::bool_attr("WM/IsCompilation", true), ab::dword_attr("Custom/Dword", 123456),
                      ab::qword_attr("Custom/Qword", (1ull << 40) + 5), ab::word_attr("Custom/Word", 513),
                      ab::bytes_attr("Custom/Bytes", bytes_of({0, 1, 2, 'a', 'b', 'c'}))};
        e.tags = content_tags(s);
        e.tags.push_back(tag_json("extended", "WM/AlbumTitle", "Album", true));
        e.tags.push_back(tag_json("extended", "WM/Year", "2020", true));
        e.tags.push_back(tag_json("extended", "WM/TrackNumber", "7", true));
        e.tags.push_back(tag_json("extended", "WM/IsCompilation", "true", false));
        e.tags.push_back(tag_json("extended", "Custom/Dword", "123456", false));
        e.tags.push_back(tag_json("extended", "Custom/Qword", "1099511627781", false));
        e.tags.push_back(tag_json("extended", "Custom/Word", "513", false));
        put("extended_every_type.wma", s, e);

        // strings without the terminating NUL, and a name without it
        ab::FileSpec n;
        n.title = "NoNul";
        n.has_content = true;
        ab::Attr a = ab::string_attr("WM/Genre", "Jazz");
        a.nul = false;
        n.extended = {a};
        Entry en;
        en.tags = {tag_json("content", "Title", "NoNul", true), tag_json("extended", "WM/Genre", "Jazz", true)};
        put("extended_no_nul.wma", n, en);

        // non-BMP text, and an empty Content Description Object
        ab::FileSpec u;
        u.title = "\xF0\x9F\x98\x80 emoji";
        Entry eu;
        eu.tags = {tag_json("content", "Title", u.title, true)};
        put("title_non_bmp.wma", u, eu);
        ab::FileSpec none;
        none.has_content = false;
        put("no_content_description.wma", none);

        // the Metadata Object and the Metadata Library Object
        ab::FileSpec m;
        m.metadata = {ab::dword_attr("MetaDword", 9), ab::bool_attr("MetaBool", true), ab::string_attr("MetaStr", "meta")};
        m.metadata[0].stream = 1;
        m.metadata[1].stream = 1;
        m.metadata[2].stream = 1;
        m.languages = {"en-US", "de-DE"};
        ab::Attr lib_str = ab::string_attr("LibStr", "lib");
        lib_str.language = 1;
        ab::Attr lib_big = ab::bytes_attr("LibBig", ab::Bytes(70000, std::byte{'x'}));
        m.library = {ab::guid_attr("LibGuid", ab::id::kHeader), lib_str, ab::bool_attr("LibBool", false), lib_big, ab::word_attr("LibWord", 65535)};
        Entry em;
        em.tags = {tag_json("metadata", "MetaDword", "9", false), tag_json("metadata", "MetaBool", "true", false),
                   tag_json("metadata", "MetaStr", "meta", true), tag_json("library", "LibStr", "lib", true),
                   tag_json("library", "LibBool", "false", false), tag_json("library", "LibWord", "65535", false)};
        put("metadata_and_library.wma", m, em);

        // a picture (the 1x1 PNG of the library tests would do; any bytes are a picture to the container)
        ab::FileSpec p;
        const ab::Bytes png = bytes_of({0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 0});
        p.extended = {ab::bytes_attr("WM/Picture", ab::picture_value(3, "image/png", "Front \xC3\xA4", png))};
        Entry ep;
        ep.pictures = 1;
        put("picture_in_extended.wma", p, ep);
        ab::FileSpec pl;
        pl.library = {ab::bytes_attr("WM/Picture", ab::picture_value(4, "image/jpeg", "", png))};
        Entry epl;
        epl.pictures = 1;
        put("picture_in_library.wma", pl, epl);
    }
    // ---- the packets
    for (const uint32_t psize : {600u, 1500u, 3200u, 8192u, 65000u}) {
        ab::FileSpec s;
        s.packet_size = psize;
        put("packets_single_" + std::to_string(psize) + ".wma", s);
        s.multiple_payloads = true;
        put("packets_multiple_" + std::to_string(psize) + ".wma", s);
    }
    {
        ab::FileSpec s;
        s.error_correction = true;
        put("packets_error_correction.wma", s);
        s.multiple_payloads = true;
        put("packets_multiple_error_correction.wma", s);
        ab::FileSpec z;
        z.multiple_payloads = true;
        z.zero_padding_field = true;
        put("packets_zero_padding_field.wma", z);
        ab::FileSpec few;
        few.media_objects = {ab::media_object(0, 1486)};
        put("one_media_object.wma", few);
    }
    // ---- the header
    {
        ab::FileSpec s;
        s.header_padding = 4096;
        put("header_padding.wma", s);
        ab::FileSpec ni;
        ni.simple_index = false;
        put("no_index.wma", ni);
        ab::FileSpec ex;
        ex.extension_children = {ab::padding_object(100)};
        ex.header_children = {ab::codec_list("Windows Media Audio V8", "128 kbps", bytes_of({1, 2})), ab::stream_bitrates({{1, 128000}})};
        put("codec_list_bitrates_extension_padding.wma", ex);
        ab::FileSpec after;
        after.top_level_after_data = {ab::object("00112233-4455-6677-8899-AABBCCDDEEFF", ab::Bytes(40, std::byte{7}))};
        put("custom_top_level_object.wma", after);
    }
    // ---- an unfinished recording: the Broadcast flag, Data Object size 50, packet count 0xFFFFFFFF
    {
        ab::FileSpec s;
        s.broadcast = true;
        s.simple_index = false;
        const ab::Built b = ab::build(s);
        Entry e;
        e.expect_problems = true;
        e.media_objects = 40;
        write("unfinished_recording.wma", ab::unfinished_recording(b), e, b);
    }

    // ---- the manifests
    for (const Entry& e : entries) {
        std::ostringstream j;
        j << "{\"file_size\": " << e.file_size << ", \"packets\": " << e.packets << ", \"media_objects\": " << e.media_objects << ", \"pictures\": " << e.pictures
          << ", \"stream_count\": " << e.streams << ", \"expect_problems\": " << (e.expect_problems ? "true" : "false") << ", \"tags\": [";
        for (size_t i = 0; i < e.tags.size(); ++i) j << (i ? ", " : "") << e.tags[i];
        j << "]}";
        std::ofstream out(fs::path(dir) / (fs::path(e.name).stem().string() + ".json"), std::ios::binary);
        out << j.str();
        REQUIRE(out.good());
    }
    WARN("exported " << entries.size() << " ASF files to " << dir);
}
