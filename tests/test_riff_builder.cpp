// SPDX-License-Identifier: LGPL-2.1-or-later
// The synthetic RIFF/RIFX/RF64/BW64/AIFF builder against the published byte patterns and layouts.  The hidden export test writes one file per
// form and chunk kind for tools/check/riff_reference.py --selftest, which reads them with ffprobe (the builder is not proven by the library).
#include "catch2/catch_amalgamated.hpp"

#include "support/matrix.hpp"
#include "support/mpeg_builder.hpp"
#include "support/riff_builder.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace rb = testsupport::riffb;
namespace fs = std::filesystem;

namespace {

uint64_t at_le(const rb::Bytes& b, size_t pos, int n) {
    uint64_t v = 0;
    for (int i = n - 1; i >= 0; --i) v = (v << 8) | std::to_integer<uint64_t>(b[pos + static_cast<size_t>(i)]);
    return v;
}
uint64_t at_be(const rb::Bytes& b, size_t pos, int n) {
    uint64_t v = 0;
    for (int i = 0; i < n; ++i) v = (v << 8) | std::to_integer<uint64_t>(b[pos + static_cast<size_t>(i)]);
    return v;
}
std::string id_at(const rb::Bytes& b, size_t pos) {
    std::string s;
    for (size_t i = 0; i < 4; ++i) s.push_back(static_cast<char>(std::to_integer<int>(b[pos + i])));
    return s;
}
std::string hex(const std::array<uint8_t, 10>& a) {
    std::string s;
    char buf[4];
    for (uint8_t b : a) {
        std::snprintf(buf, sizeof buf, "%02X", b);
        s += buf;
    }
    return s;
}

}  // namespace

TEST_CASE("ext80 matches the published IEEE 754 extended patterns", "[riff-builder]") {
    CHECK(hex(rb::ext80(44100)) == "400EAC440000000000" "00");
    CHECK(hex(rb::ext80(48000)) == "400EBB800000000000" "00");
    CHECK(hex(rb::ext80(8000)) == "400BFA000000000000" "00");
    CHECK(hex(rb::ext80(22050)) == "400DAC440000000000" "00");
    CHECK(hex(rb::ext80(96000)) == "400FBB800000000000" "00");
    CHECK(hex(rb::ext80(1)) == "3FFF8000000000000000");
    CHECK(hex(rb::ext80(0)) == "00000000000000000000");
}

TEST_CASE("a pad byte follows an odd chunk, inside a LIST too", "[riff-builder]") {
    const rb::Bytes f = rb::file(rb::Form::Riff, {rb::Chunk{"odd ", rb::Bytes(3, std::byte{7}), {}}, rb::Chunk{"next", rb::Bytes(2, std::byte{9}), {}}});
    REQUIRE(f.size() == 12 + 8 + 4 + 8 + 2);
    CHECK(at_le(f, 16, 4) == 3);
    CHECK(f[23] == std::byte{0});                    // the pad byte
    CHECK(id_at(f, 24) == "next");
    CHECK(at_le(f, 4, 4) == f.size() - 8);

    const rb::Chunk l = rb::list("INFO", {rb::zstr("INAM", "ab"), rb::zstr("IART", "abc")});   // 3 bytes (odd), 4 bytes
    // LIST payload: "INFO", INAM header + 3 + pad, IART header + 4
    REQUIRE(l.payload.size() == 4 + 8 + 3 + 1 + 8 + 4);
    CHECK(id_at(l.payload, 4) == "INAM");
    CHECK(at_le(l.payload, 8, 4) == 3);              // the size excludes the pad byte
    CHECK(l.payload[4 + 8 + 3] == std::byte{0});     // the pad byte inside the LIST
    CHECK(id_at(l.payload, 4 + 8 + 4) == "IART");
    // an odd LIST gets its own pad byte
    const rb::Chunk odd_list = rb::list("INFO", {rb::Chunk{"IXXX", rb::Bytes(1, std::byte{1}), {}}});   // payload 4 + 8 + 1 + 1 = 14: even
    CHECK(odd_list.payload.size() % 2 == 0);
}

TEST_CASE("a declared size is written as given while the pad byte follows the real payload", "[riff-builder]") {
    const rb::Bytes f = rb::file(rb::Form::Riff, {rb::Chunk{"data", rb::Bytes(3, std::byte{1}), 1000}}, 77);
    CHECK(at_le(f, 4, 4) == 77);
    CHECK(at_le(f, 16, 4) == 1000);
    CHECK(f.size() == 12 + 8 + 3 + 1);
}

TEST_CASE("the form size is the file size minus 8 for every form", "[riff-builder]") {
    const rb::Bytes pcm = rb::pcm_payload(5, 1, 8);   // 5 bytes: odd
    for (rb::Form form : {rb::Form::Riff, rb::Form::Rifx, rb::Form::Aiff, rb::Form::Aifc}) {
        std::vector<rb::Chunk> chunks;
        if (form == rb::Form::Aiff || form == rb::Form::Aifc) {
            if (form == rb::Form::Aifc) chunks.push_back(rb::fver());
            chunks.push_back(form == rb::Form::Aifc ? rb::comm_c(1, 5, 8, 8000, "NONE", "not compressed") : rb::comm(1, 5, 8, 8000));
            chunks.push_back(rb::ssnd(pcm));
        } else {
            chunks = {rb::fmt_pcm(1, 8000, 8, 1, form == rb::Form::Rifx), rb::data(pcm)};
        }
        const rb::Bytes f = rb::file(form, chunks);
        const bool be = form != rb::Form::Riff;
        CHECK((be ? at_be(f, 4, 4) : at_le(f, 4, 4)) == f.size() - 8);
        CHECK(f.size() % 2 == 0);
    }
}

TEST_CASE("RIFX and FORM sizes are big endian", "[riff-builder]") {
    const rb::Bytes x = rb::file(rb::Form::Rifx, {rb::fmt_pcm(2, 44100, 16, 1, true), rb::data(rb::pcm_payload(4, 2, 16, true))});
    CHECK(id_at(x, 0) == "RIFX");
    CHECK(id_at(x, 8) == "WAVE");
    CHECK(at_be(x, 4, 4) == x.size() - 8);
    CHECK(at_be(x, 16, 4) == 16);                // fmt size
    CHECK(at_be(x, 20, 2) == 1);                 // wFormatTag
    CHECK(at_be(x, 22, 2) == 2);                 // channels
    CHECK(at_be(x, 24, 4) == 44100);
    CHECK(at_be(x, 28, 4) == 44100u * 4);        // nAvgBytesPerSec
    CHECK(at_be(x, 32, 2) == 4);                 // nBlockAlign
    CHECK(at_be(x, 34, 2) == 16);
    CHECK(at_be(x, 40, 4) == 16);                // data size

    const rb::Bytes a = rb::file(rb::Form::Aiff, {rb::comm(2, 4, 16, 44100), rb::ssnd(rb::pcm_payload(4, 2, 16, true))});
    CHECK(id_at(a, 0) == "FORM");
    CHECK(id_at(a, 8) == "AIFF");
    CHECK(at_be(a, 4, 4) == a.size() - 8);
    CHECK(id_at(a, 12) == "COMM");
    CHECK(at_be(a, 16, 4) == 18);
    CHECK(at_be(a, 20, 2) == 2);                 // channels
    CHECK(at_be(a, 22, 4) == 4);                 // frames
    CHECK(at_be(a, 26, 2) == 16);                // sample size
    CHECK(hex({static_cast<uint8_t>(a[28]), static_cast<uint8_t>(a[29]), static_cast<uint8_t>(a[30]), static_cast<uint8_t>(a[31]),
               static_cast<uint8_t>(a[32]), static_cast<uint8_t>(a[33]), static_cast<uint8_t>(a[34]), static_cast<uint8_t>(a[35]),
               static_cast<uint8_t>(a[36]), static_cast<uint8_t>(a[37])}) == "400EAC440000000000" "00");
    CHECK(id_at(a, 38) == "SSND");
    CHECK(at_be(a, 42, 4) == 8 + 16);
}

TEST_CASE("an odd AIFF-C compressionName is padded to an even pstring", "[riff-builder]") {
    const rb::Chunk even = rb::comm_c(1, 0, 16, 8000, "NONE", "abc");       // pstring 1 + 3 = 4: no pad
    CHECK(even.payload.size() == 18 + 4 + 4);
    const rb::Chunk odd = rb::comm_c(1, 0, 16, 8000, "NONE", "abcd");       // 1 + 4 = 5: one pad byte
    REQUIRE(odd.payload.size() == 18 + 4 + 6);
    CHECK(id_at(odd.payload, 18) == "NONE");
    CHECK(odd.payload[22] == std::byte{4});
    CHECK(odd.payload[27] == std::byte{0});
    const rb::Chunk empty = rb::comm_c(1, 0, 16, 8000, "NONE", "");         // 1: padded to 2
    CHECK(empty.payload.size() == 18 + 4 + 2);
    // the chunk itself has an even size here, so no chunk pad byte follows
    const rb::Bytes f = rb::file(rb::Form::Aifc, {rb::fver(), odd});
    CHECK(f.size() == 12 + 12 + 8 + odd.payload.size());
}

TEST_CASE("SSND offset puts zero bytes in front of the frames; COMT and text chunks pad", "[riff-builder]") {
    const rb::Chunk s = rb::ssnd(rb::Bytes(4, std::byte{5}), 3, 0);
    REQUIRE(s.payload.size() == 8 + 3 + 4);
    CHECK(at_be(s.payload, 0, 4) == 3);
    CHECK(s.payload[8] == std::byte{0});
    CHECK(s.payload[11] == std::byte{5});
    const rb::Chunk c = rb::comt({{0x11223344, 7, "abc"}, {1, 0, "ab"}});
    // 2 + (8 + 3 + 1 pad) + (8 + 2)
    REQUIRE(c.payload.size() == 2 + 12 + 10);
    CHECK(at_be(c.payload, 0, 2) == 2);
    CHECK(at_be(c.payload, 2, 4) == 0x11223344);
    CHECK(at_be(c.payload, 6, 2) == 7);
    CHECK(at_be(c.payload, 8, 2) == 3);
    CHECK(c.payload[13] == std::byte{0});
    const rb::Bytes f = rb::file(rb::Form::Aiff, {rb::text("NAME", "abc")});
    CHECK(at_be(f, 16, 4) == 3);
    CHECK(f.size() == 12 + 8 + 3 + 1);
}

TEST_CASE("RF64 and BW64 headers carry 0xFFFFFFFF and the ds64 fields lie at their offsets", "[riff-builder]") {
    for (rb::Form form : {rb::Form::Rf64, rb::Form::Bw64}) {
        const rb::Bytes pcm = rb::pcm_payload(10, 2, 16);
        const rb::Bytes f = rb::file(form, {rb::ds64(0x123456789ull, 40, form == rb::Form::Rf64 ? 10 : 0, {{"axml", 0x100000001ull}}),
                                            rb::fmt_pcm(2, 48000, 16), rb::Chunk{"data", pcm, 0xFFFFFFFFull}});
        CHECK(id_at(f, 0) == (form == rb::Form::Rf64 ? "RF64" : "BW64"));
        CHECK(at_le(f, 4, 4) == 0xFFFFFFFFull);
        CHECK(id_at(f, 8) == "WAVE");
        CHECK(id_at(f, 12) == "ds64");
        CHECK(at_le(f, 16, 4) == 28 + 12);        // ds64 chunk size with one table entry
        CHECK(at_le(f, 20, 8) == 0x123456789ull); // riffSize
        CHECK(at_le(f, 28, 8) == 40);             // dataSize
        CHECK(at_le(f, 36, 8) == (form == rb::Form::Rf64 ? 10u : 0u));   // sampleCount / dummy
        CHECK(at_le(f, 44, 4) == 1);              // tableLength
        CHECK(id_at(f, 48) == "axml");
        CHECK(at_le(f, 52, 8) == 0x100000001ull);
        CHECK(id_at(f, 60) == "fmt ");
        CHECK(at_le(f, 60 + 8 + 16 + 4, 4) == 0xFFFFFFFFull);   // data size -1
        // the form size 0xFFFFFFFF can still be overridden on purpose
        CHECK(at_le(rb::file(form, {}, 5), 4, 4) == 5);
    }
}

TEST_CASE("fmt chunks have the sizes of their definitions", "[riff-builder]") {
    CHECK(rb::fmt_pcm(2, 44100, 16).payload.size() == 16);
    CHECK(rb::fmt_ex(6, 1, 8000, 8000, 1, 8, {}).payload.size() == 18);
    const rb::Chunk ext = rb::fmt_extensible(6, 48000, 24, 24, 0x3F, rb::ks_subformat(1));
    REQUIRE(ext.payload.size() == 40);
    CHECK(at_le(ext.payload, 0, 2) == 0xFFFE);
    CHECK(at_le(ext.payload, 16, 2) == 22);       // cbSize
    CHECK(at_le(ext.payload, 18, 2) == 24);       // valid bits
    CHECK(at_le(ext.payload, 20, 4) == 0x3F);     // channel mask
    // KSDATAFORMAT_SUBTYPE_PCM {00000001-0000-0010-8000-00AA00389B71}
    const unsigned char pcm_guid[16] = {1, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71};
    for (size_t i = 0; i < 16; ++i) CHECK(std::to_integer<int>(ext.payload[24 + i]) == pcm_guid[i]);
    CHECK(rb::ks_subformat(3)[0] == 3);           // IEEE float
    CHECK(rb::fmt_mpeg1(2, 44100, 16000, 4).payload.size() == 40);
    const rb::Chunk m3 = rb::fmt_mpeg3(2, 44100, 16000);
    REQUIRE(m3.payload.size() == 30);
    CHECK(at_le(m3.payload, 0, 2) == 0x55);
    CHECK(at_le(m3.payload, 14, 2) == 0);         // bits
    CHECK(at_le(m3.payload, 16, 2) == 12);        // cbSize
    CHECK(at_le(m3.payload, 18, 2) == 1);         // wID
    CHECK(at_le(m3.payload, 26, 2) == 1);         // nFramesPerBlock
}

TEST_CASE("bext and cart have their published fixed sizes", "[riff-builder]") {
    rb::BextSpec b;
    b.description = "d";
    b.coding_history = "A=PCM\r\n";
    const rb::Chunk bc = rb::bext(b);
    CHECK(bc.payload.size() == 602 + 7);
    CHECK(at_le(bc.payload, 346, 2) == 2);         // Version at 256 + 32 + 32 + 10 + 8 + 8
    rb::CartSpec c;
    c.title = "T";
    c.tag_text = "x";
    c.post_timer[0] = {"USR1", 5};
    const rb::Chunk cc = rb::cart(c);
    CHECK(cc.payload.size() == 2048 + 1);
    CHECK(at_le(cc.payload, 684, 4) == 0x31525355);   // PostTimer[0] usage "USR1"
    CHECK(at_le(cc.payload, 688, 4) == 5);
}

TEST_CASE("pcm_payload is a ramp in the byte order and signedness of the format", "[riff-builder]") {
    const rb::Bytes u8 = rb::pcm_payload(3, 1, 8);
    CHECK(u8.size() == 3);
    CHECK(u8[1] == std::byte{37});
    const rb::Bytes s16 = rb::pcm_payload(2, 1, 16);
    const rb::Bytes b16 = rb::pcm_payload(2, 1, 16, true);
    CHECK(at_le(s16, 2, 2) == at_be(b16, 2, 2));
    CHECK(rb::pcm_payload(2, 2, 24).size() == 12);
    CHECK(rb::pcm_payload(1, 1, 12).size() == 2);
}

TEST_CASE("SparseSource returns the given bytes and zeros, 4 GiB without the memory", "[riff-builder]") {
    const uint64_t size = (1ull << 32) + 100;
    rb::SparseSource s(size, {{10, rb::Bytes{std::byte{1}, std::byte{2}, std::byte{3}}}, {size - 2, rb::Bytes{std::byte{8}, std::byte{9}}}});
    CHECK(s.size() == size);
    std::vector<std::byte> buf(6, std::byte{0xEE});
    CHECK(s.read_at(8, buf) == 6);
    CHECK(buf == std::vector<std::byte>{std::byte{0}, std::byte{0}, std::byte{1}, std::byte{2}, std::byte{3}, std::byte{0}});
    std::vector<std::byte> tail(5, std::byte{0xEE});
    CHECK(s.read_at(size - 3, tail) == 3);   // clipped at the end
    CHECK(tail[0] == std::byte{0});
    CHECK(tail[1] == std::byte{8});
    CHECK(tail[2] == std::byte{9});
    CHECK(s.read_at(size, tail) == 0);
    std::vector<std::byte> mid(4, std::byte{0xEE});
    CHECK(s.read_at(1ull << 32, mid) == 4);
    CHECK(mid == std::vector<std::byte>(4, std::byte{0}));
}

// ---- the export for tools/check/riff_reference.py --selftest

namespace {

struct Entry {
    std::string name, form;
    uint32_t rate = 0;
    unsigned channels = 0;
    unsigned bits = 0;         // 0: not checked (compressed)
    uint64_t frames = 0;
    uint64_t audio_bytes = 0;  // the bytes of the data/SSND sound data the builder put in (0: not given)
    std::vector<std::string> chunks;
    std::map<std::string, std::string> tags;   // ffprobe format tag names
    bool external_reader = true;
    std::string note;
};

std::string json_escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '\r')
            out += "\\r";
        else if (c == '\n')
            out += "\\n";
        else {
            if (c == '"' || c == '\\') out += '\\';
            out += c;
        }
    }
    return out;
}

}  // namespace

TEST_CASE("export one file per form and chunk kind for the ffprobe self-check", "[.riff-builder-export]") {
    const std::string dir = testsupport::env_var("AG4_EXPORT_DIR");
    if (dir.empty()) {
        WARN("AG4_EXPORT_DIR is not set: nothing exported");
        return;
    }
    fs::create_directories(dir);
    std::vector<Entry> entries;
    auto put = [&](Entry e, rb::Form form, const std::vector<rb::Chunk>& chunks) {
        const rb::Bytes bytes = rb::file(form, chunks);
        std::ofstream out(fs::path(dir) / e.name, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        REQUIRE(out.good());
        for (const rb::Chunk& c : chunks) e.chunks.push_back(c.id);
        entries.push_back(std::move(e));
    };
    auto entry = [](std::string name, std::string form, uint32_t rate, unsigned channels, unsigned bits, uint64_t frames, uint64_t audio_bytes) {
        Entry e;
        e.name = std::move(name);
        e.form = std::move(form);
        e.rate = rate;
        e.channels = channels;
        e.bits = bits;
        e.frames = frames;
        e.audio_bytes = audio_bytes;
        return e;
    };

    const size_t N = 441;
    // ---- WAVE
    {
        const rb::Bytes d = rb::pcm_payload(N, 1, 8);
        put(entry("wav_pcm8_mono.wav", "RIFF", 8000, 1, 8, N, d.size()), rb::Form::Riff, {rb::fmt_pcm(1, 8000, 8), rb::data(d)});
    }
    {
        const rb::Bytes d = rb::pcm_payload(N, 2, 16);
        put(entry("wav_pcm16_stereo.wav", "RIFF", 44100, 2, 16, N, d.size()), rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::data(d)});
        // an odd number of data bytes: the pad byte before the next chunk
        const rb::Bytes odd = rb::pcm_payload(N, 1, 8);
        Entry e = entry("wav_pcm8_odd_then_info.wav", "RIFF", 11025, 1, 8, N, odd.size());
        e.tags = {{"title", "Odd"}, {"artist", "Pad"}};
        put(e, rb::Form::Riff, {rb::fmt_pcm(1, 11025, 8), rb::data(odd), rb::list("INFO", {rb::zstr("INAM", "Odd"), rb::zstr("IART", "Pad")})});
    }
    {
        const rb::Bytes d = rb::pcm_payload(N, 6, 24);
        put(entry("wav_ext24_6ch.wav", "RIFF", 48000, 6, 24, N, d.size()), rb::Form::Riff,
            {rb::fmt_extensible(6, 48000, 24, 24, 0x3F, rb::ks_subformat(1)), rb::data(d)});
    }
    {
        rb::Bytes d;
        for (size_t i = 0; i < N * 2; ++i) {   // IEEE 754 single precision, little endian: 0.5, -0.5, 0.25, ...
            const uint32_t pattern[4] = {0x3F000000u, 0xBF000000u, 0x3E800000u, 0x00000000u};
            rb::detail::put_le(d, pattern[i % 4], 4);
        }
        put(entry("wav_float32_stereo.wav", "RIFF", 32000, 2, 32, N, d.size()), rb::Form::Riff,
            {rb::fmt_ex(3, 2, 32000, 32000 * 8, 8, 32, {}), rb::fact(N), rb::data(d)});
    }
    {
        const rb::Bytes d(N, std::byte{0xD5});   // A-law silence
        put(entry("wav_alaw.wav", "RIFF", 8000, 1, 8, N, d.size()), rb::Form::Riff, {rb::fmt_ex(6, 1, 8000, 8000, 1, 8, {}), rb::fact(N), rb::data(d)});
        const rb::Bytes u(N, std::byte{0xFF});   // mu-law silence
        put(entry("wav_mulaw.wav", "RIFF", 8000, 1, 8, N, u.size()), rb::Form::Riff, {rb::fmt_ex(7, 1, 8000, 8000, 1, 8, {}), rb::fact(N), rb::data(u)});
    }
    {
        const size_t frames = 20;
        const rb::Bytes mp3 = testsupport::mpegb::cbr(frames, testsupport::mpegb::FrameSpec{});
        const rb::Bytes d(mp3.begin(), mp3.end());
        Entry e = entry("wav_mpeg_layer3.wav", "RIFF", 44100, 2, 0, frames * 1152, d.size());
        put(e, rb::Form::Riff, {rb::fmt_mpeg3(2, 44100, 16000), rb::fact(static_cast<uint32_t>(frames * 1152)), rb::data(d)});
    }
    {
        const rb::Bytes d = rb::pcm_payload(N, 1, 16);
        Entry e = entry("wav_info_cset.wav", "RIFF", 22050, 1, 16, N, d.size());
        e.tags = {{"title", "Titel"}, {"artist", "Artist"}, {"album", "Album"}, {"date", "2026-10-10"}, {"genre", "Rock"},
                  {"comment", "A comment"}, {"copyright", "(C) me"}, {"encoder", "riff_builder"}};
        put(e, rb::Form::Riff,
            {rb::fmt_pcm(1, 22050, 16), rb::data(d),
             rb::list("INFO", {rb::cset(1252), rb::zstr("INAM", "Titel"), rb::zstr("IART", "Artist"), rb::zstr("IPRD", "Album"),
                               rb::zstr("ICRD", "2026-10-10"), rb::zstr("IGNR", "Rock"), rb::zstr("ICMT", "A comment"),
                               rb::zstr("ICOP", "(C) me"), rb::zstr("ISFT", "riff_builder")})});
    }
    {
        const rb::Bytes d = rb::pcm_payload(N, 2, 16);
        rb::BextSpec b;
        b.description = "A description";
        b.originator = "AG4";
        b.originator_reference = "REF0001";
        b.time_reference = 0x100000005ull;
        b.loudness_value = -2300;
        b.coding_history = "A=PCM,F=44100,W=16,M=stereo,T=builder\r\n";
        rb::CartSpec c;
        c.title = "Cart title";
        c.artist = "Cart artist";
        c.tag_text = "text";
        Entry e = entry("wav_bext_cart_disp.wav", "RIFF", 44100, 2, 16, N, d.size());
        e.tags = {{"comment", "A description"}, {"encoded_by", "AG4"}, {"originator_reference", "REF0001"}, {"time_reference", "4294967301"},
                  {"coding_history", "A=PCM,F=44100,W=16,M=stereo,T=builder\r\n"}};
        put(e, rb::Form::Riff,
            {rb::fmt_pcm(2, 44100, 16), rb::bext(b), rb::cart(c), rb::disp(1, rb::Bytes{std::byte{'h'}, std::byte{'i'}, std::byte{0}}), rb::data(d)});
    }
    {
        const rb::Bytes d = rb::pcm_payload(N, 2, 16, true);
        put(entry("rifx_pcm16.wav", "RIFX", 44100, 2, 16, N, d.size()), rb::Form::Rifx, {rb::fmt_pcm(2, 44100, 16, 1, true), rb::data(d)});
    }
    {
        const rb::Bytes d = rb::pcm_payload(N, 2, 16);
        put(entry("rf64_pcm16.wav", "RF64", 44100, 2, 16, N, d.size()), rb::Form::Rf64,
            {rb::ds64(4 + 8 + 28 + 8 + 16 + 8 + d.size(), d.size(), N), rb::fmt_pcm(2, 44100, 16), rb::Chunk{"data", d, 0xFFFFFFFFull}});
        put(entry("bw64_pcm16.wav", "BW64", 44100, 2, 16, N, d.size()), rb::Form::Bw64,
            {rb::ds64(4 + 8 + 28 + 8 + 16 + 8 + d.size(), d.size(), 0), rb::fmt_pcm(2, 44100, 16), rb::Chunk{"data", d, 0xFFFFFFFFull}});
    }
    {
        // LIST/wavl: two data chunks and a silence; the wave data of the specification, which FFmpeg's wav demuxer does not implement
        const rb::Bytes d1 = rb::pcm_payload(100, 1, 16), d2 = rb::pcm_payload(50, 1, 16);
        Entry e = entry("wav_wavl.wav", "RIFF", 8000, 1, 16, 100 + 25 + 50, d1.size() + d2.size());
        e.external_reader = false;
        e.note = "LIST/wavl: FFmpeg's wav demuxer does not implement it";
        put(e, rb::Form::Riff, {rb::fmt_pcm(1, 8000, 16), rb::fact(175), rb::list("wavl", {rb::data(d1), rb::slnt(25), rb::data(d2)})});
    }
    // ---- AIFF and AIFF-C
    {
        const rb::Bytes d = rb::pcm_payload(N, 2, 16, true, true);
        put(entry("aiff_pcm16_stereo.aif", "AIFF", 44100, 2, 16, N, d.size()), rb::Form::Aiff, {rb::comm(2, N, 16, 44100), rb::ssnd(d)});
        const rb::Bytes d8 = rb::pcm_payload(N, 1, 8, true, true);
        put(entry("aiff_pcm8.aif", "AIFF", 8000, 1, 8, N, d8.size()), rb::Form::Aiff, {rb::comm(1, N, 8, 8000), rb::ssnd(d8)});
        const rb::Bytes d24 = rb::pcm_payload(N, 1, 24, true, true);
        put(entry("aiff_pcm24_rate96000.aif", "AIFF", 96000, 1, 24, N, d24.size()), rb::Form::Aiff, {rb::comm(1, N, 24, 96000), rb::ssnd(d24)});
        const rb::Bytes d22 = rb::pcm_payload(N, 1, 16, true, true);
        put(entry("aiff_rate22050.aif", "AIFF", 22050, 1, 16, N, d22.size()), rb::Form::Aiff, {rb::comm(1, N, 16, 22050), rb::ssnd(d22)});
    }
    {
        const rb::Bytes d = rb::pcm_payload(N, 2, 16, true, true);
        put(entry("aifc_none.aifc", "AIFC", 44100, 2, 16, N, d.size()), rb::Form::Aifc,
            {rb::fver(), rb::comm_c(2, N, 16, 44100, "NONE", "not compressed"), rb::ssnd(d)});   // 14 characters: even pstring + pad
        put(entry("aifc_none_oddname.aifc", "AIFC", 44100, 2, 16, N, d.size()), rb::Form::Aifc,
            {rb::fver(), rb::comm_c(2, N, 16, 44100, "NONE", "uncompressed"), rb::ssnd(d)});
        const rb::Bytes le = rb::pcm_payload(N, 2, 16, false);   // sowt: the same samples, little endian
        Entry e = entry("aifc_sowt.aifc", "AIFC", 44100, 2, 16, N, le.size());
        e.note = "sowt: little-endian PCM in AIFF-C, a type after the 1991 draft";
        put(e, rb::Form::Aifc, {rb::fver(), rb::comm_c(2, N, 16, 44100, "sowt", "Linux/Intel"), rb::ssnd(le)});
    }
    {
        const rb::Bytes d = rb::pcm_payload(N, 1, 16, true, true);
        Entry e = entry("aiff_text.aif", "AIFF", 44100, 1, 16, N, d.size());
        e.tags = {{"title", "Name"}, {"author", "Author"}, {"copyright", "Copy"}, {"comment", "Anno"}};
        put(e, rb::Form::Aiff,
            {rb::comm(1, N, 16, 44100), rb::text("NAME", "Name"), rb::text("AUTH", "Author"), rb::text("(c) ", "Copy"), rb::text("ANNO", "Anno"),
             rb::ssnd(d)});
        // odd text lengths: the pad byte between the text chunks
        Entry o = entry("aiff_text_odd.aif", "AIFF", 44100, 1, 16, N, d.size());
        o.tags = {{"title", "Odd"}, {"author", "Auth"}};
        put(o, rb::Form::Aiff, {rb::comm(1, N, 16, 44100), rb::text("NAME", "Odd"), rb::text("AUTH", "Auth"), rb::ssnd(d)});
    }
    {
        const rb::Bytes d = rb::pcm_payload(N, 1, 16, true, true);
        Entry e = entry("aiff_ssnd_offset.aif", "AIFF", 44100, 1, 16, N, d.size());
        e.note = "SSND with offset 6 and block size 0";
        put(e, rb::Form::Aiff, {rb::comm(1, N, 16, 44100), rb::ssnd(d, 6, 0)});
    }

    std::ostringstream json;
    json << "{\n  \"files\": [\n";
    for (size_t i = 0; i < entries.size(); ++i) {
        const Entry& e = entries[i];
        json << "    {\"name\": \"" << e.name << "\", \"form\": \"" << e.form << "\", \"rate\": " << e.rate << ", \"channels\": " << e.channels
             << ", \"bits\": " << e.bits << ", \"frames\": " << e.frames << ", \"audio_bytes\": " << e.audio_bytes << ", \"chunks\": [";
        for (size_t k = 0; k < e.chunks.size(); ++k) json << (k ? ", " : "") << "\"" << e.chunks[k] << "\"";
        json << "], \"tags\": {";
        size_t k = 0;
        for (const auto& [key, value] : e.tags) json << (k++ ? ", " : "") << "\"" << key << "\": \"" << json_escape(value) << "\"";
        json << "}, \"external_reader\": " << (e.external_reader ? "true" : "false") << ", \"note\": \"" << json_escape(e.note) << "\"}"
             << (i + 1 < entries.size() ? "," : "") << "\n";
    }
    json << "  ]\n}\n";
    std::ofstream manifest(fs::path(dir) / "manifest.json", std::ios::binary);
    manifest << json.str();
    REQUIRE(manifest.good());
    CHECK(entries.size() >= 20);
}
