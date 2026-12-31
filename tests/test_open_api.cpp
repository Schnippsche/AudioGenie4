// SPDX-License-Identifier: LGPL-2.1-or-later
// ag4_open, ag4_open_w, ag4_get_identity and ag4_get_audio_properties.  Sample rate, channels and bit rate of the fixtures as PyAV (FFmpeg)
// reports them; the channel mode from the header bits of their audio frames (joint stereo; ffmpeg's Info frame says stereo, but it is no audio
// frame); the other values are those of the MPEG reader, whose tests check them against FFmpeg and the Python reference.
#include "catch2/catch_amalgamated.hpp"

#include "formats/mpeg_reader.hpp"
#include "io/source.hpp"
#include "support/flac_builder.hpp"
#include "support/memory_io.hpp"
#include "support/mp4_builder.hpp"
#include "support/riff_builder.hpp"
#include "support/tempdir.hpp"

#include <ag4/ag4.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace testsupport;
namespace rb = testsupport::riffb;
namespace fb = testsupport::flacb;
namespace m4 = testsupport::mp4b;

namespace {

std::vector<std::byte> fixture(const std::string& name) {
    std::ifstream in(std::string(AG4_TEST_DATA_DIR) + "/mp3/" + name, std::ios::binary);
    REQUIRE(in);
    const std::vector<char> c((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::byte> b;
    for (char x : c) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(x)));
    return b;
}

std::string fixture_path(const std::string& name) { return std::string(AG4_TEST_DATA_DIR) + "/mp3/" + name; }

struct Handle {
    ag4_file* file = nullptr;
    ~Handle() { ag4_close(file); }
};

ag4_audio_properties properties(const ag4_file* f) {
    ag4_audio_properties p{};
    p.struct_size = sizeof p;
    REQUIRE(ag4_get_audio_properties(f, &p, nullptr) == AG4_OK);
    return p;
}

}  // namespace

TEST_CASE("ag4_open: the fixtures, their identity and audio properties") {
    struct Expected {
        const char* name;
        int32_t sample_rate, channels, channel_mode, bitrate;
    };
    for (const Expected& e : {Expected{"tagged.mp3", 44100, 2, AG4_CHANNEL_MODE_JOINT_STEREO, 128000}, Expected{"with_cover.mp3", 44100, 2, AG4_CHANNEL_MODE_JOINT_STEREO, 128000},
                              Expected{"mono_22k.mp3", 22050, 1, AG4_CHANNEL_MODE_MONO, 64000}, Expected{"no_tags_cbr.mp3", 44100, 2, AG4_CHANNEL_MODE_JOINT_STEREO, 128000},
                              Expected{"id3v1_only.mp3", 44100, 2, AG4_CHANNEL_MODE_JOINT_STEREO, 128000}}) {
        INFO(e.name);
        Handle h;
        REQUIRE(ag4_open(fixture_path(e.name).c_str(), nullptr, &h.file, nullptr) == AG4_OK);
        REQUIRE(h.file != nullptr);
        const ag4_audio_properties p = properties(h.file);
        CHECK(p.sample_rate == e.sample_rate);
        CHECK(p.channels == e.channels);
        CHECK(p.bitrate_nominal == e.bitrate);
        // the rest is the reader's model, mapped field by field
        const auto bytes = fixture(e.name);
        ag4::MemorySource mem(bytes);
        const ag4::FileModel m = ag4::read_mpeg_audio(mem, ag4::ReaderOptions{});
        CHECK(p.samples == static_cast<int64_t>(m.audio.samples));
        CHECK(p.samples_exact == (m.audio.samples_exact ? 1 : 0));
        CHECK(p.duration_ms == static_cast<int64_t>(ag4::duration_ms(m.audio)));
        CHECK(p.encoder_delay == static_cast<int32_t>(m.audio.encoder_delay));
        CHECK(p.encoder_padding == static_cast<int32_t>(m.audio.encoder_padding));
        CHECK(p.vbr == (m.audio.vbr ? 1 : 0));
        CHECK(p.bitrate_average == static_cast<int32_t>(m.audio.bitrate_average));
        CHECK(p.audio_start == static_cast<int64_t>(m.audio_ranges.ranges.front().offset));
        CHECK(p.audio_end == static_cast<int64_t>(m.audio_ranges.ranges.back().end()));
        CHECK(p.channel_mode == e.channel_mode);
        ag4_identity id{};
        id.struct_size = sizeof id;
        REQUIRE(ag4_get_identity(h.file, &id, nullptr) == AG4_OK);
        CHECK(id.container == AG4_CONTAINER_MPEG_AUDIO);
        CHECK(id.codec == AG4_CODEC_MP3);
        CHECK(id.layer == 3);
        CHECK(id.version == (e.sample_rate == 22050 ? 20 : 10));
        CHECK(id.confidence == 100);   // the extension is .mp3
        int32_t state = 0;
        CHECK(ag4_get_state(h.file, &state) == AG4_OK);
        CHECK(state == AG4_STATE_ANALYZED);
    }
}

TEST_CASE("ag4_open: a path that is not ASCII, as UTF-8 and as UTF-16") {
    TempDir dir;
    const std::filesystem::path path = dir.path() / std::filesystem::path(u8"Ärger ♫ \U0001F3B5.mp3");
    write_file(path, fixture("tagged.mp3"));
    Handle a;
    REQUIRE(ag4_open(utf8(path).c_str(), nullptr, &a.file, nullptr) == AG4_OK);
    CHECK(properties(a.file).sample_rate == 44100);
    const std::u16string wide = path.u16string();
    std::vector<uint16_t> w(wide.begin(), wide.end());
    w.push_back(0);
    Handle b;
    REQUIRE(ag4_open_w(w.data(), nullptr, &b.file, nullptr) == AG4_OK);
    CHECK(properties(b.file).samples == properties(a.file).samples);
    // an unpaired surrogate names no file that UTF-8 can name
    std::vector<uint16_t> broken = {u'a', 0xD800, u'.', u'm', u'p', u'3', 0};
    ag4_file* none = reinterpret_cast<ag4_file*>(1);
    CHECK(ag4_open_w(broken.data(), nullptr, &none, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(none == nullptr);
}

TEST_CASE("ag4_open: custom I/O") {
    MemoryStream s;
    s.data = fixture("with_cover.mp3");
    const ag4_io io = memory_io(s, "mp3");
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.io = &io;
    Handle h;
    REQUIRE(ag4_open(nullptr, &o, &h.file, nullptr) == AG4_OK);
    CHECK(properties(h.file).sample_rate == 44100);
    Handle w;
    REQUIRE(ag4_open_w(nullptr, &o, &w.file, nullptr) == AG4_OK);
}

TEST_CASE("ag4_open: what cannot be opened") {
    ag4_file* f = reinterpret_cast<ag4_file*>(1);
    ag4_error* err = nullptr;
    CHECK(ag4_open((fixture_path("tagged.mp3") + ".missing").c_str(), nullptr, &f, &err) == AG4_NOT_FOUND);
    CHECK(f == nullptr);
    REQUIRE(err != nullptr);
    ag4_error_info info{};
    info.struct_size = sizeof info;
    CHECK(ag4_error_get(err, &info) == AG4_OK);
    CHECK(info.status == AG4_NOT_FOUND);
    ag4_error_free(err);
    CHECK(ag4_open(AG4_TEST_DATA_DIR, nullptr, &f, nullptr) == AG4_NOT_REGULAR_FILE);
    CHECK(ag4_open(nullptr, nullptr, &f, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_open(fixture_path("tagged.mp3").c_str(), nullptr, nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    ag4_call_options small{};
    small.struct_size = 4;
    CHECK(ag4_open(fixture_path("tagged.mp3").c_str(), &small, &f, nullptr) == AG4_INVALID_ARGUMENT);
    // a file of a format without a reader (TTA2)
    TempDir dir;
    const auto tta = dir.path() / "a.tta";
    std::vector<std::byte> bytes(400, std::byte{0});
    bytes[0] = std::byte{'T'}, bytes[1] = std::byte{'T'}, bytes[2] = std::byte{'A'}, bytes[3] = std::byte{'2'};
    write_file(tta, bytes);
    CHECK(ag4_open(utf8(tta).c_str(), nullptr, &f, nullptr) == AG4_UNSUPPORTED_FORMAT);
    // "OggS" and zeros: a page header whose checksum does not match and no valid page behind it (M2.6g)
    const auto ogg = dir.path() / "a.ogg";
    bytes.assign(400, std::byte{0});
    bytes[0] = std::byte{'O'}, bytes[1] = std::byte{'g'}, bytes[2] = std::byte{'g'}, bytes[3] = std::byte{'S'};
    write_file(ogg, bytes);
    CHECK(ag4_open(utf8(ogg).c_str(), nullptr, &f, nullptr) == AG4_INVALID_STRUCTURE);
}

// An RF64 or BW64 file whose ds64 carries the real RIFF size (the first pass builds the file, the second writes its size into ds64).
static rb::Bytes rf64_file(rb::Form form, const rb::Bytes& pcm, const std::vector<rb::Chunk>& extra = {}) {
    std::vector<rb::Chunk> chunks = {rb::ds64(0, pcm.size(), pcm.size() / 4), rb::fmt_pcm(2, 8000, 16), rb::data(pcm)};
    chunks.insert(chunks.end(), extra.begin(), extra.end());
    rb::Bytes f = rb::file(form, chunks);
    chunks[0] = rb::ds64(f.size() - 8, pcm.size(), pcm.size() / 4);
    return rb::file(form, chunks);
}

TEST_CASE("ag4_open: WAV, RIFX, RF64, BW64, AIFF and AIFF-C files: identity, properties and fields") {
    const rb::Bytes pcm = rb::pcm_payload(1000, 2, 16);
    const rb::Bytes pcm_be = rb::pcm_payload(1000, 2, 16, true);
    const rb::Bytes sound = rb::pcm_payload(1000, 2, 16, true, true);
    const rb::Chunk info = rb::list("INFO", {rb::zstr("INAM", "Title"), rb::zstr("IART", "Artist")});
    struct Case {
        const char* name;
        rb::Bytes bytes;
        int32_t container, codec, version;
        int32_t raw_codec;
    };
    const std::vector<Case> cases = {
        {"RIFF", rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 8000, 16), rb::data(pcm), info}), AG4_CONTAINER_WAV, AG4_CODEC_PCM, 0, 1},
        {"RIFX", rb::file(rb::Form::Rifx, {rb::fmt_pcm(2, 8000, 16, 1, true), rb::data(pcm_be), rb::list("INFO", {rb::zstr("INAM", "Title"), rb::zstr("IART", "Artist")}, true)}),
         AG4_CONTAINER_RIFX, AG4_CODEC_PCM, 0, 1},
        {"RF64", rf64_file(rb::Form::Rf64, pcm, {info}), AG4_CONTAINER_RF64, AG4_CODEC_PCM, 0, 1},
        {"BW64", rf64_file(rb::Form::Bw64, pcm, {info}), AG4_CONTAINER_BW64, AG4_CODEC_PCM, 0, 1},
        {"AIFF", rb::file(rb::Form::Aiff, {rb::comm(2, 1000, 16, 8000), rb::ssnd(sound), rb::text("NAME", "Title"), rb::text("AUTH", "Artist")}),
         AG4_CONTAINER_AIFF, AG4_CODEC_PCM, 1, 0},
        {"AIFF-C", rb::file(rb::Form::Aifc, {rb::fver(), rb::comm_c(2, 1000, 16, 8000, "NONE", "not compressed"), rb::ssnd(sound), rb::text("NAME", "Title"), rb::text("AUTH", "Artist")}),
         AG4_CONTAINER_AIFF, AG4_CODEC_PCM, 2, 0x4E4F4E45 /* "NONE" */},
    };
    for (const Case& c : cases) {
        INFO(c.name);
        MemoryStream s;
        s.data = c.bytes;
        const ag4_io io = memory_io(s, "wav");
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.io = &io;
        Handle h;
        REQUIRE(ag4_open(nullptr, &o, &h.file, nullptr) == AG4_OK);
        ag4_identity id{};
        id.struct_size = sizeof id;
        REQUIRE(ag4_get_identity(h.file, &id, nullptr) == AG4_OK);
        CHECK(id.container == c.container);
        CHECK(id.codec == c.codec);
        CHECK(id.version == c.version);
        CHECK(id.raw_codec_id == c.raw_codec);
        CHECK(id.confidence == 100);
        const ag4_audio_properties p = properties(h.file);
        CHECK(p.sample_rate == 8000);
        CHECK(p.channels == 2);
        CHECK(p.samples == 1000);
        CHECK(p.samples_exact == 1);
        char buf[64] = {};
        int32_t needed = 0;
        REQUIRE(ag4_get_field(h.file, AG4_FIELD_TITLE, buf, sizeof buf, &needed, nullptr) == AG4_OK);
        CHECK(std::string(buf) == "Title");
    }
    // a signature without a reader is still not supported (TTA2), also one that is FORM but not AIFF
    for (const std::string& sig : {std::string("TTA2"), std::string("FORM\0\0\0\0" "8SVX", 12)}) {
        MemoryStream s;
        for (const char ch : sig) s.data.push_back(static_cast<std::byte>(ch));
        s.data.resize(400, std::byte{0});
        const ag4_io io = memory_io(s, "ogg");
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.io = &io;
        ag4_file* f = nullptr;
        CHECK(ag4_open(nullptr, &o, &f, nullptr) == AG4_UNSUPPORTED_FORMAT);
    }
}

namespace {

std::string field_of(const ag4_file* f, int32_t field) {
    char buf[64] = {};
    int32_t needed = 0;
    REQUIRE(ag4_get_field(f, field, buf, sizeof buf, &needed, nullptr) == AG4_OK);
    return buf;
}

}  // namespace

TEST_CASE("ag4_open: FLAC files: identity, properties, the Title field") {
    const auto flac_spec = [](uint32_t rate, unsigned channels, unsigned bits) {
        fb::StreamSpec s;
        s.rate = rate;
        s.channels = channels;
        s.bits = bits;
        s.total_samples = 5000;
        s.block_size = 1152;
        return s;
    };
    const fb::Block comment = fb::vorbis_comment("ag4 test", {"TITLE=Title", "ARTIST=Artist"});
    struct Case {
        const char* name;
        fb::StreamSpec spec;
        int32_t channels, mode, speaker_mask, bits;
        int64_t samples, samples_exact;
    };
    fb::StreamSpec variable = flac_spec(44100, 2, 16);
    variable.variable = true;
    fb::StreamSpec unknown = flac_spec(48000, 2, 16);
    unknown.streaminfo_total = false;
    const std::vector<Case> cases = {
        {"fixed", flac_spec(44100, 2, 16), 2, AG4_CHANNEL_MODE_STEREO, 0x3, 16, 5000, 1},
        {"variable", variable, 2, AG4_CHANNEL_MODE_STEREO, 0x3, 16, 5000, 1},
        {"total samples 0", unknown, 2, AG4_CHANNEL_MODE_STEREO, 0x3, 16, 5000, 1},
        {"6 channels", flac_spec(48000, 6, 24), 6, AG4_CHANNEL_MODE_MULTICHANNEL, 0x3F, 24, 5000, 1},
    };
    for (const Case& c : cases) {
        INFO(c.name);
        MemoryStream s;
        s.data = fb::stream_of(fb::audio(c.spec), {comment});
        const ag4_io io = memory_io(s, "flac");
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.io = &io;
        Handle h;
        REQUIRE(ag4_open(nullptr, &o, &h.file, nullptr) == AG4_OK);
        ag4_identity id{};
        id.struct_size = sizeof id;
        REQUIRE(ag4_get_identity(h.file, &id, nullptr) == AG4_OK);
        CHECK(id.container == AG4_CONTAINER_FLAC);
        CHECK(id.codec == AG4_CODEC_FLAC);
        CHECK(id.confidence == 100);
        const ag4_audio_properties p = properties(h.file);
        CHECK(p.sample_rate == static_cast<int32_t>(c.spec.rate));
        CHECK(p.channels == c.channels);
        CHECK(p.channel_mode == c.mode);
        CHECK(p.speaker_mask == c.speaker_mask);
        CHECK(p.bits_per_sample == c.bits);
        CHECK(p.samples == c.samples);
        CHECK(p.samples_exact == c.samples_exact);
        CHECK(field_of(h.file, AG4_FIELD_TITLE) == "Title");
        CHECK(field_of(h.file, AG4_FIELD_ARTIST) == "Artist");
    }
}

TEST_CASE("ag4_open: a FLAC picture through the picture API") {
    std::ifstream in(std::string(AG4_TEST_DATA_DIR) + "/images/rgb.png", std::ios::binary);   // 70 x 3 pixels, 24 bits
    REQUIRE(in);
    const std::vector<char> c((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    fb::Bytes png;
    for (char x : c) png.push_back(static_cast<std::byte>(static_cast<unsigned char>(x)));
    fb::StreamSpec spec;
    spec.total_samples = 3000;
    // the width and height in the block are wrong on purpose: the API reads them from the image
    MemoryStream s;
    s.data = fb::stream_of(fb::audio(spec), {fb::vorbis_comment("v", {"TITLE=T"}), fb::picture(3, "image/png", "Front", 1, 1, 8, 0, png)});
    const ag4_io io = memory_io(s, "flac");
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.io = &io;
    Handle h;
    REQUIRE(ag4_open(nullptr, &o, &h.file, nullptr) == AG4_OK);
    int32_t count = 0;
    REQUIRE(ag4_list_pictures(h.file, nullptr, 0, &count, nullptr) == AG4_OK);
    REQUIRE(count == 1);
    int64_t id = 0;
    REQUIRE(ag4_list_pictures(h.file, &id, 1, &count, nullptr) == AG4_OK);
    ag4_picture_info p{};
    p.struct_size = sizeof p;
    REQUIRE(ag4_get_picture_info(h.file, id, &p, nullptr) == AG4_OK);
    CHECK(p.type == AG4_PICTURE_FRONT_COVER);
    CHECK(p.image_format == AG4_IMAGE_PNG);
    CHECK(p.width == 70);
    CHECK(p.height == 3);
    CHECK(p.depth == 24);
    CHECK(p.linked == 0);
    CHECK(p.size == static_cast<int64_t>(png.size()));
    char mime[32] = {};
    int32_t needed = 0;
    REQUIRE(ag4_get_picture_string(h.file, id, AG4_PICTURE_TEXT_MIME, mime, sizeof mime, &needed, nullptr) == AG4_OK);
    CHECK(std::string(mime) == "image/png");
    std::vector<uint8_t> bytes(png.size());
    REQUIRE(ag4_read_picture(h.file, id, nullptr, bytes.data(), static_cast<int32_t>(bytes.size()), &needed, nullptr) == AG4_OK);
    CHECK(needed == static_cast<int32_t>(png.size()));
    CHECK(std::memcmp(bytes.data(), png.data(), png.size()) == 0);
    ag4_tag_info tag{};
    tag.struct_size = sizeof tag;
    REQUIRE(ag4_get_tag_info(h.file, p.tag_id, &tag, nullptr) == AG4_OK);
    CHECK(tag.type == AG4_TAG_FLAC_PICTURES);
}

TEST_CASE("ag4_open: an MP4 file: identity, properties, fields and the cover through the picture API", "[mp4]") {
    std::ifstream in(std::string(AG4_TEST_DATA_DIR) + "/images/rgb.png", std::ios::binary);   // 70 x 3 pixels, 24 bits
    REQUIRE(in);
    const std::vector<char> c((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    m4::Bytes png;
    for (char x : c) png.push_back(static_cast<std::byte>(static_cast<unsigned char>(x)));
    m4::tracks::Aac aac;
    aac.frames = 43;
    m4::MovieSpec spec;
    spec.tracks = {m4::tracks::aac(aac)};
    spec.moov_extra = m4::udta({m4::itunes_meta({m4::text_item(m4::cc("nam"), "Title"), m4::text_item(m4::cc("ART"), "Artist"), m4::trkn(4, 9),
                                                 m4::covr({m4::Image{14, png}})})});
    MemoryStream s;
    s.data = m4::file_of(spec).bytes;
    const ag4_io io = memory_io(s, "m4a");
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.io = &io;
    Handle h;
    REQUIRE(ag4_open(nullptr, &o, &h.file, nullptr) == AG4_OK);
    ag4_identity id{};
    id.struct_size = sizeof id;
    REQUIRE(ag4_get_identity(h.file, &id, nullptr) == AG4_OK);
    CHECK(id.container == AG4_CONTAINER_MP4);
    CHECK(id.codec == AG4_CODEC_AAC);
    CHECK(id.raw_codec_id == 0x6D703461);   // "mp4a"
    CHECK(id.version == 0x4D344120);        // "M4A "
    CHECK(id.profile == 2);                 // AAC LC
    const ag4_audio_properties p = properties(h.file);
    CHECK(p.sample_rate == 44100);
    CHECK(p.channels == 2);
    CHECK(p.samples == 43 * 1024);
    CHECK(p.samples_exact == 1);
    CHECK(field_of(h.file, AG4_FIELD_TITLE) == "Title");
    CHECK(field_of(h.file, AG4_FIELD_ARTIST) == "Artist");
    CHECK(field_of(h.file, AG4_FIELD_TRACK) == "4");
    CHECK(field_of(h.file, AG4_FIELD_TRACK_TOTAL) == "9");
    int64_t pid = 0;
    int32_t count = 0;
    REQUIRE(ag4_list_pictures(h.file, &pid, 1, &count, nullptr) == AG4_OK);
    REQUIRE(count == 1);
    ag4_picture_info pi{};
    pi.struct_size = sizeof pi;
    REQUIRE(ag4_get_picture_info(h.file, pid, &pi, nullptr) == AG4_OK);
    CHECK(pi.type == AG4_PICTURE_FRONT_COVER);
    CHECK(pi.image_format == AG4_IMAGE_PNG);
    CHECK(pi.width == 70);
    CHECK(pi.height == 3);
    std::vector<uint8_t> bytes(png.size());
    int32_t needed = 0;
    REQUIRE(ag4_read_picture(h.file, pid, nullptr, bytes.data(), static_cast<int32_t>(bytes.size()), &needed, nullptr) == AG4_OK);
    CHECK(std::memcmp(bytes.data(), png.data(), png.size()) == 0);
    ag4_tag_info tag{};
    tag.struct_size = sizeof tag;
    REQUIRE(ag4_get_tag_info(h.file, pi.tag_id, &tag, nullptr) == AG4_OK);
    CHECK(tag.type == AG4_TAG_MP4_ILST);
}

TEST_CASE("ag4_get_identity, ag4_get_audio_properties: the arguments are checked") {
    Handle h;
    REQUIRE(ag4_open(fixture_path("tagged.mp3").c_str(), nullptr, &h.file, nullptr) == AG4_OK);
    ag4_audio_properties p{};
    // the first version of the structure ends in front of rate_multiplier (80 bytes): one byte less is too small
    p.struct_size = 79;
    CHECK(ag4_get_audio_properties(h.file, &p, nullptr) == AG4_INVALID_ARGUMENT);
    p.struct_size = sizeof p;
    CHECK(ag4_get_audio_properties(nullptr, &p, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_get_audio_properties(h.file, nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    ag4_identity id{};
    id.struct_size = sizeof id - 1;
    CHECK(ag4_get_identity(h.file, &id, nullptr) == AG4_INVALID_ARGUMENT);
    // a bigger structure of a later version keeps its struct_size
    struct Bigger {
        ag4_audio_properties p;
        int64_t later;
    } big{};
    big.p.struct_size = sizeof big;
    CHECK(ag4_get_audio_properties(h.file, &big.p, nullptr) == AG4_OK);
    CHECK(big.p.struct_size == static_cast<int32_t>(sizeof big));
}

TEST_CASE("ag4_get_audio_properties: a caller of the first version (80 bytes) gets the fields in front of rate_multiplier and nothing behind them") {
    Handle h;
    REQUIRE(ag4_open(fixture_path("tagged.mp3").c_str(), nullptr, &h.file, nullptr) == AG4_OK);
    ag4_audio_properties full{};
    full.struct_size = sizeof full;
    REQUIRE(ag4_get_audio_properties(h.file, &full, nullptr) == AG4_OK);
    CHECK(full.rate_multiplier == 0);
    CHECK(full.reserved == 0);
    // the bytes behind the first 80 are the caller's: a sentinel there stays
    unsigned char buf[sizeof(ag4_audio_properties)];
    std::memset(buf, 0xA5, sizeof buf);
    const int32_t first_size = 80;
    std::memcpy(buf, &first_size, sizeof first_size);
    REQUIRE(ag4_get_audio_properties(h.file, reinterpret_cast<ag4_audio_properties*>(buf), nullptr) == AG4_OK);
    for (size_t i = 80; i < sizeof buf; ++i) CHECK(buf[i] == 0xA5);
    CHECK(std::memcmp(buf + 4, reinterpret_cast<const unsigned char*>(&full) + 4, 76) == 0);
}

TEST_CASE("ag4_open: an MP4 file of 600,000 empty trak boxes fails with AG4_LIMIT_EXCEEDED (MaxMemoryPerHandle)", "[mp4]") {
    const std::vector<std::byte> trak = m4::box("trak");
    std::vector<std::byte> traks;
    traks.reserve(600000 * trak.size());
    for (int i = 0; i < 600000; ++i) m4::append(traks, trak);
    MemoryStream s;
    s.data = m4::cat({m4::ftyp("M4A ", 0, {"M4A ", "isom"}), m4::box("moov", traks)});
    const ag4_io io = memory_io(s, "m4a");
    ag4_config* c = nullptr;
    REQUIRE(ag4_config_create(&c, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(c, AG4_OPT_MAX_MEMORY_PER_HANDLE, 128 * 1048576, nullptr) == AG4_OK);   // the 32-bit default in both builds
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.config = c;
    o.io = &io;
    ag4_file* f = reinterpret_cast<ag4_file*>(1);
    CHECK(ag4_open(nullptr, &o, &f, nullptr) == AG4_LIMIT_EXCEEDED);
    CHECK(f == nullptr);
    if (f != nullptr) ag4_close(f);
    ag4_config_free(c);
}
