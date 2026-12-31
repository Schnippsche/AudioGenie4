// SPDX-License-Identifier: LGPL-2.1-or-later
// The peak memory of an analysis (docs/concept/AudioGenie4-Concept.md): max_memory_per_handle bounds what an analysis keeps and
// holds meanwhile, not only what it keeps.  Each case is a file with one tag value of N bytes (once of 'a', once of 0xE9, which is no UTF-8 and
// becomes two bytes per byte as Windows-1252 or Latin-1 text), built in memory and opened through custom I/O with max_memory_per_handle and
// max_tag_size of 8 MiB (N = 6 MiB = 3/4 of the limit).  The open must succeed or fail with AG4_LIMIT_EXCEEDED, and the largest heap the open
// reached must stay within the limit plus 1 MiB (the read buffers and the part that does not depend on the input).  The counting allocator
// (counting_allocator.cpp) replaces operator new in this executable only.  The peak is asserted in release builds only: the debug CRT adds its
// own headers to every block.  Every case prints one line: its status, the measured peak and the bound.
#include "catch2/catch_amalgamated.hpp"

#include "counting_allocator.hpp"
#include "support/ape_builder.hpp"
#include "support/asf_builder.hpp"
#include "support/flac_builder.hpp"
#include "support/id3v2_builder.hpp"
#include "support/memory_io.hpp"
#include "support/mp4_builder.hpp"
#include "support/mpeg_builder.hpp"
#include "support/riff_builder.hpp"

#include <ag4/ag4.h>

#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace apeb = testsupport::apeb;
namespace asfb = testsupport::asfb;
namespace fb = testsupport::flacb;
namespace m4 = testsupport::mp4b;
namespace rb = testsupport::riffb;
namespace mpb = testsupport::mpegb;
namespace i3 = id3v2_builder;
using Bytes = std::vector<std::byte>;

namespace {

constexpr uint64_t kMiB = 1024 * 1024;
constexpr uint64_t kLimit = 8 * kMiB;         // max_memory_per_handle and max_tag_size
constexpr uint64_t kSlack = 1 * kMiB;         // the read buffers and the part that does not depend on the input
constexpr size_t kBig = 6 * kMiB;             // 3/4 of the limit
constexpr size_t kLarge = 1 * kMiB;           // a normal large tag that must still open

enum class Fill { A, E9 };

std::string value_of(size_t n, Fill f) { return std::string(n, f == Fill::A ? 'a' : '\xE9'); }

// For the UTF-16 files (ASF): n bytes of UTF-16 are n/2 characters, 'a' or U+00E9 (UTF-8 C3 A9, which the builder converts).
std::string wide_value_of(size_t n, Fill f) {
    std::string s;
    s.reserve(n);
    for (size_t i = 0; i < n / 2; ++i) s += f == Fill::A ? std::string("a") : std::string("\xC3\xA9");
    return s;
}

Bytes bytes_of(const std::string& s) {
    Bytes b;
    b.reserve(s.size());
    for (char c : s) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    return b;
}

Bytes concat(const Bytes& a, const Bytes& b) {
    Bytes r = a;
    r.insert(r.end(), b.begin(), b.end());
    return r;
}

Bytes mp3() { return mpb::cbr(40, mpb::FrameSpec{}); }

// ---- the files (the value of N bytes is built into each one) ---------------------------------------------------------------------------------

// MP3, then an APEv2 tag (header, one item "Title", footer: apeb::detail::ape_tag_bytes writes them as the APEv2 specification says).
Bytes mp3_ape(const std::string& v) {
    apeb::Spec s;
    s.ape_items = {{"Title", v}};
    uint64_t total = 0;
    return concat(mp3(), apeb::detail::ape_tag_bytes(s, total));
}

// An ID3v2.3 tag in front of the MP3 with one TXXX frame: encoding 0 (ISO-8859-1), an empty description, the value.
Bytes mp3_id3v2(const std::string& v) {
    Bytes data = i3::b({0, 0});
    i3::put(data, bytes_of(v));
    return concat(i3::tag_bytes(3, 0, i3::frame("TXXX", data, 0, 3)), mp3());
}

Bytes flac_vorbis(const std::string& v) {
    const fb::Audio a = fb::audio(fb::StreamSpec{});
    return fb::stream_of(a, {fb::vorbis_comment("ag4", {"TITLE=" + v})});
}

// A PICTURE block whose image data are n bytes (the type, the media type and the description are short).
Bytes flac_picture(size_t n) {
    const fb::Audio a = fb::audio(fb::StreamSpec{});
    return fb::stream_of(a, {fb::picture(3, "image/png", "", 1, 1, 24, 0, Bytes(n, std::byte{0x89}))});
}

// A Vorbis comment field METADATA_BLOCK_PICTURE with the base64 of a PICTURE of image_bytes bytes (the field is 4/3 of that).
Bytes flac_vorbis_picture(size_t image_bytes) {
    const fb::Audio a = fb::audio(fb::StreamSpec{});
    const fb::Block pic = fb::picture(3, "image/png", "", 1, 1, 24, 0, Bytes(image_bytes, std::byte{0x89}));
    return fb::stream_of(a, {fb::vorbis_comment("ag4", {"METADATA_BLOCK_PICTURE=" + fb::base64(pic.payload)})});
}

Bytes wav_info(const std::string& v) {
    return rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::data(rb::pcm_payload(100, 2, 16)), rb::list("INFO", {rb::zstr("INAM", v)})});
}

Bytes aiff_name(const std::string& v) {
    return rb::file(rb::Form::Aiff, {rb::comm(2, 100, 16, 44100), rb::ssnd(rb::pcm_payload(100, 2, 16, true, true)), rb::text("NAME", v)});
}

// MP4 with the iTunes item (c)nam (data type 1: UTF-8) under moov/udta/meta/ilst.
Bytes mp4_nam(const std::string& v) {
    m4::MovieSpec spec;
    spec.tracks = {m4::tracks::pcm(m4::tracks::Pcm{})};
    spec.moov_extra = m4::udta({m4::itunes_meta({m4::text_item(m4::cc("nam"), v)})});
    return m4::file_of(spec).bytes;
}

// ASF/WMA.  The Extended Content Description Object stores a value length in 16 bits (at most 65,535 bytes), so a value of megabytes goes into the
// Metadata Object of the Header Extension Object (data length in 32 bits, specification 4.7).
Bytes wma_metadata(const std::string& utf8) {
    asfb::FileSpec spec;
    spec.metadata = {asfb::string_attr("WM/AlbumTitle", utf8)};
    return asfb::build(spec).bytes;
}

// ---- the cases -----------------------------------------------------------------------------------------------------------------------------

struct Case {
    std::string name;
    std::function<Bytes()> build;
    bool must_open;   // a normal large tag: the open succeeds
};

std::vector<Case> cases() {
    std::vector<Case> all;
    const auto both = [&](const std::string& format, const std::function<Bytes(const std::string&)>& make) {
        all.push_back({format + " a x 6MiB", [=] { return make(value_of(kBig, Fill::A)); }, false});
        all.push_back({format + " E9 x 6MiB", [=] { return make(value_of(kBig, Fill::E9)); }, false});
        all.push_back({format + " a x 1MiB", [=] { return make(value_of(kLarge, Fill::A)); }, true});
    };
    both("mp3+ape", mp3_ape);
    both("mp3+id3v2.3 TXXX", mp3_id3v2);
    both("flac vorbis", flac_vorbis);
    both("wav INFO INAM", wav_info);
    both("aiff NAME", aiff_name);
    both("mp4 (c)nam", mp4_nam);
    // UTF-16 formats: N bytes of UTF-16 are N/2 characters
    all.push_back({"wma metadata a x 6MiB(utf16)", [] { return wma_metadata(wide_value_of(kBig, Fill::A)); }, false});
    all.push_back({"wma metadata U+E9 x 6MiB(utf16)", [] { return wma_metadata(wide_value_of(kBig, Fill::E9)); }, false});
    all.push_back({"wma metadata a x 1MiB(utf16)", [] { return wma_metadata(wide_value_of(kLarge, Fill::A)); }, true});
    // pictures: the bytes are no text, one fill only
    all.push_back({"flac PICTURE 6MiB", [] { return flac_picture(kBig); }, false});
    all.push_back({"flac PICTURE 1MiB", [] { return flac_picture(kLarge); }, true});
    // the base64 field is 4/3 of the picture: 4.5 MiB of image data are a field of 6 MiB
    all.push_back({"flac vorbis picture b64 6MiB", [] { return flac_vorbis_picture(kBig * 3 / 4); }, false});
    all.push_back({"flac vorbis picture b64 1MiB", [] { return flac_vorbis_picture(kLarge * 3 / 4); }, true});
    return all;
}

struct Config {
    ag4_config* c = nullptr;
    Config() {
        REQUIRE(ag4_config_create(&c, nullptr) == AG4_OK);
        REQUIRE(ag4_config_set_int(c, AG4_OPT_MAX_MEMORY_PER_HANDLE, static_cast<int64_t>(kLimit), nullptr) == AG4_OK);
        REQUIRE(ag4_config_set_int(c, AG4_OPT_MAX_TAG_SIZE, static_cast<int64_t>(kLimit), nullptr) == AG4_OK);
    }
    ~Config() { ag4_config_free(c); }
    Config(const Config&) = delete;
    Config& operator=(const Config&) = delete;
};

}  // namespace

TEST_CASE("the peak heap of ag4_open stays within max_memory_per_handle") {
    Config config;
    for (const Case& c : cases()) {
        INFO(c.name);
        testsupport::MemoryStream stream;
        stream.data = c.build();
        const ag4_io io = testsupport::memory_io(stream);
        ag4_call_options options{};
        options.struct_size = sizeof options;
        options.config = config.c;
        options.io = &io;
        ag4_file* file = nullptr;

        ag4test::reset_peak();
        const uint64_t base = ag4test::current_bytes();
        const ag4_status status = ag4_open(nullptr, &options, &file, nullptr);
        const uint64_t peak = ag4test::peak_bytes() - base;
        ag4_close(file);

        const uint64_t bound = kLimit + kSlack;
        const bool status_ok = status == AG4_OK || status == AG4_LIMIT_EXCEEDED;
        const bool normal_ok = !c.must_open || status == AG4_OK;
        const bool peak_ok = peak <= bound;
#ifdef NDEBUG
        const bool pass = status_ok && normal_ok && peak_ok;
#else
        const bool pass = status_ok && normal_ok;   // the debug CRT adds its own headers: the peak is not asserted
#endif
        std::printf("%-34s status %5d  peak %10llu  bound %10llu  %s\n", c.name.c_str(), static_cast<int>(status), static_cast<unsigned long long>(peak),
                    static_cast<unsigned long long>(bound), pass ? "PASS" : "FAIL");

        CHECK(status_ok);
        CHECK(normal_ok);
#ifdef NDEBUG
        CHECK(peak_ok);
#else
        (void)peak_ok;
#endif
    }
}

// A text that fits: the peak is its raw bytes and its text once, not the growth of the string while it is decoded (the decoder reserves the
// size it charged).
TEST_CASE("the peak heap of a text that fits is its raw bytes and its text") {
    Config config;
    const uint64_t n = 3 * 1024 * 1024;
    const std::vector<std::pair<std::string, std::function<Bytes()>>> texts = {
        {"mp3+ape a x 3MiB", [=] { return mp3_ape(value_of(n, Fill::A)); }},
        {"mp3+id3v2.3 TXXX a x 3MiB", [=] { return mp3_id3v2(value_of(n, Fill::A)); }},
        {"flac vorbis E9 x 1.5MiB", [=] { return flac_vorbis(value_of(n / 2, Fill::E9)); }},
    };
    for (const auto& [name, build] : texts) {
        INFO(name);
        testsupport::MemoryStream stream;
        stream.data = build();
        const ag4_io io = testsupport::memory_io(stream);
        ag4_call_options options{};
        options.struct_size = sizeof options;
        options.config = config.c;
        options.io = &io;
        ag4_file* file = nullptr;

        ag4test::reset_peak();
        const uint64_t base = ag4test::current_bytes();
        const ag4_status status = ag4_open(nullptr, &options, &file, nullptr);
        const uint64_t peak = ag4test::peak_bytes() - base;
        ag4_close(file);
        CHECK(status == AG4_OK);
#ifdef NDEBUG
        CHECK(peak <= 2 * n + kSlack);   // the raw bytes held, the text of n bytes (2 x n / 2 for the 0xE9 case)
#else
        (void)peak;
#endif
    }
}
