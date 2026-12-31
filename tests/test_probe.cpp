// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "formats/aac_reader.hpp"
#include "formats/probe.hpp"
#include "io/source.hpp"
#include "support/ape_builder.hpp"
#include "support/mpeg_builder.hpp"
#include "support/riff_builder.hpp"
#include "support/tempdir.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <cstring>
#include <string>

using namespace ag4;
using namespace testsupport;
using namespace testsupport::mpegb;

namespace {

FormatInfo probe_of(const Bytes& data, std::string_view hint = {}) {
    MemorySource src(data);
    return probe(src, hint, Limits::defaults());
}

Bytes be32(uint32_t v) {
    return {static_cast<std::byte>(v >> 24), static_cast<std::byte>(v >> 16), static_cast<std::byte>(v >> 8), static_cast<std::byte>(v)};
}

// An Ogg page header (27 bytes, a bos page) with one segment, followed by the first bytes of the packet.
Bytes ogg(std::string_view packet_start, uint8_t flags = 0x02) {
    Bytes b = text("OggS");
    b.push_back(std::byte{0});      // stream_structure_version
    b.push_back(static_cast<std::byte>(flags));
    append(b, zeros(20));
    b.push_back(std::byte{1});    // one segment
    b.push_back(std::byte{30});   // its length
    append(b, text(packet_start));
    append(b, zeros(40));
    return b;
}

// An ADTS frame of `length` bytes (sample rate index 4 = 44.1 kHz, 2 channels).
Bytes adts(uint32_t length) {
    Bytes b(length, std::byte{0});
    b[0] = std::byte{0xFF};
    b[1] = std::byte{0xF1};
    b[2] = static_cast<std::byte>((1u << 6) | (4u << 2));
    b[3] = static_cast<std::byte>((2u << 6) | ((length >> 11) & 3u));
    b[4] = static_cast<std::byte>((length >> 3) & 0xFFu);
    b[5] = static_cast<std::byte>(((length & 7u) << 5) | 0x1Fu);
    b[6] = std::byte{0xFC};
    return b;
}

struct Stream {
    Bytes data;
};

ag4_status AG4_CALL stream_size(void* user, int64_t* out) {
    *out = static_cast<int64_t>(static_cast<Stream*>(user)->data.size());
    return AG4_OK;
}

int32_t AG4_CALL stream_read(void* user, int64_t offset, uint8_t* buf, int32_t length) {
    const Bytes& d = static_cast<Stream*>(user)->data;
    if (offset < 0 || offset >= static_cast<int64_t>(d.size())) return 0;
    const int64_t n = std::min<int64_t>(length, static_cast<int64_t>(d.size()) - offset);
    std::memcpy(buf, d.data() + offset, static_cast<size_t>(n));
    return static_cast<int32_t>(n);
}

}  // namespace

TEST_CASE("probe: the unique signatures") {
    CHECK(probe_of(cat({text("fLaC"), zeros(100)})).container == Container::Flac);
    CHECK(probe_of(cat({text("fLaC"), zeros(100)})).confidence == 100);
    CHECK(probe_of(ogg("\x01vorbis")).codec == Codec::Vorbis);
    CHECK(probe_of(ogg("OpusHead")).codec == Codec::Opus);
    CHECK(probe_of(ogg("\x7F" "FLAC")).codec == Codec::Flac);
    CHECK(probe_of(ogg("Speex   ")).codec == Codec::Speex);
    CHECK(probe_of(ogg("\x01vorbis")).confidence == 100);
    CHECK(probe_of(ogg("\x01vorbis")).container == Container::Ogg);
    const FormatInfo mp4 = probe_of(cat({be32(24), text("ftypM4A "), zeros(100)}));
    CHECK(mp4.container == Container::Mp4);
    CHECK(mp4.version == 0x4D344120u);   // the major brand "M4A " (M2.6c, Decision 2)
    CHECK(mp4.raw_codec_id == 0);        // the sample entry is known to the reader only
    CHECK(probe_of(cat({text("RIFF"), zeros(4), text("WAVE"), zeros(100)})).container == Container::Wav);
    CHECK(probe_of(cat({text("RF64"), zeros(4), text("WAVE"), zeros(100)})).container == Container::Rf64);
    CHECK(probe_of(cat({text("RIFX"), zeros(4), text("WAVE"), zeros(100)})).container == Container::Rifx);
    CHECK(probe_of(cat({text("RIFF"), zeros(4), text("AVI "), zeros(100)})).container == Container::Unknown);   // RIFF but not WAVE
    const Bytes asf = {std::byte{0x30}, std::byte{0x26}, std::byte{0xB2}, std::byte{0x75}, std::byte{0x8E}, std::byte{0x66}, std::byte{0xCF},
                       std::byte{0x11}, std::byte{0xA6}, std::byte{0xD9}, std::byte{0x00}, std::byte{0xAA}, std::byte{0x00}, std::byte{0x62},
                       std::byte{0xCE}, std::byte{0x6C}};
    CHECK(probe_of(cat({asf, zeros(100)})).container == Container::Asf);
    CHECK(probe_of(cat({text("MAC "), zeros(100)})).container == Container::MonkeysAudio);
    CHECK(probe_of(cat({text("wvpk"), zeros(100)})).container == Container::WavPack);
    CHECK(probe_of(cat({text("TTA1"), zeros(100)})).container == Container::Tta);
    CHECK(probe_of(cat({text("TTA2"), zeros(100)})).container == Container::Tta);   // the reader refuses it by name
    CHECK(probe_of(cat({text("MPCK"), zeros(100)})).container == Container::Musepack);
    CHECK(probe_of(cat({text("MP+"), zeros(100)})).container == Container::Musepack);
    CHECK(probe_of(cat({text("ADIF"), zeros(100)})).container == Container::AacAdif);
    const FormatInfo aac = probe_of(cat({adts(300), adts(310), adts(290), adts(305)}));
    CHECK(aac.container == Container::AacAdts);
    CHECK(aac.codec == Codec::Aac);
    CHECK(probe_of(cat({adts(300), zeros(400)})).container == Container::Unknown);   // one ADTS frame is no chain
}

TEST_CASE("probe: fLaC also behind one or more ID3v2 tags") {
    const Bytes flac = cat({text("fLaC"), zeros(100)});
    for (const Bytes& tagged : {id3v2(3000), cat({id3v2(300), id3v2(500)}), Bytes{}}) {
        const FormatInfo f = probe_of(cat({tagged, flac}));
        CHECK(f.container == Container::Flac);
        CHECK(f.codec == Codec::Flac);
        CHECK(f.confidence == 100);
    }
}

TEST_CASE("probe: BW64, AIFF and AIFF-C, also behind an ID3v2 tag; other FORM types are no match") {
    namespace rb = testsupport::riffb;
    const Bytes pcm = rb::pcm_payload(10, 2, 16);
    const Bytes bw64 = rb::file(rb::Form::Bw64, {rb::ds64(0, 0, 0), rb::fmt_pcm(2, 8000, 16), rb::data(pcm)});
    const Bytes aiff = rb::file(rb::Form::Aiff, {rb::comm(2, 10, 16, 8000), rb::ssnd(pcm)});
    const Bytes aifc = rb::file(rb::Form::Aifc, {rb::fver(), rb::comm_c(2, 10, 16, 8000, "NONE", "not compressed"), rb::ssnd(pcm)});
    CHECK(probe_of(cat({text("BW64"), zeros(4), text("WAVE"), zeros(100)})).container == Container::Bw64);
    CHECK(probe_of(cat({text("BW64"), zeros(4), text("WAVE"), zeros(100)})).confidence == 100);
    CHECK(probe_of(bw64).container == Container::Bw64);
    for (const Bytes& tagged : {id3v2(3000), Bytes{}}) {
        const FormatInfo b = probe_of(cat({tagged, bw64}));
        CHECK(b.container == Container::Bw64);
        CHECK(b.confidence == 100);
        const FormatInfo a = probe_of(cat({tagged, aiff}));
        CHECK(a.container == Container::Aiff);
        CHECK(a.version == 1);
        CHECK(a.confidence == 100);
        CHECK(a.raw_codec_id == 0);
        const FormatInfo c = probe_of(cat({tagged, aifc}));
        CHECK(c.container == Container::Aiff);
        CHECK(c.version == 2);   // AIFC: the signature of the form type; the compression type is the reader's business
        CHECK(c.confidence == 100);
    }
    CHECK(probe_of(cat({text("FORM"), zeros(4), text("8SVX"), zeros(100)})).container == Container::Unknown);
    CHECK(probe_of(cat({text("FORM"), zeros(4), text("ILBM"), zeros(100)})).container == Container::Unknown);
    CHECK(probe_of(cat({text("BW64"), zeros(4), text("AVI "), zeros(100)})).container == Container::Unknown);
}

TEST_CASE("probe: MPEG audio, its version and layer, behind an ID3v2 tag") {
    const FormatInfo plain = probe_of(cbr(20, FrameSpec{}));
    CHECK(plain.container == Container::MpegAudio);
    CHECK(plain.codec == Codec::Mp3);
    CHECK(plain.version == 10);
    CHECK(plain.layer == 3);
    CHECK(plain.confidence == 90);

    FrameSpec mono22;
    mono22.version = 2;
    mono22.kbps = 64;
    mono22.sample_rate = 22050;
    mono22.mode = 3;
    const FormatInfo tagged = probe_of(cat({id3v2(3000), cbr(20, mono22)}));
    CHECK(tagged.container == Container::MpegAudio);
    CHECK(tagged.version == 20);

    // a WAV file with an ID3v2 tag in front: the signature behind the tag counts
    CHECK(probe_of(cat({id3v2(3000), text("RIFF"), zeros(4), text("WAVE"), zeros(100)})).container == Container::Wav);
    // a large tag: the head is read once more behind it
    CHECK(probe_of(cat({id3v2(50000), cbr(20, FrameSpec{})})).container == Container::MpegAudio);
}

TEST_CASE("probe: MPEG frames far behind the tags, within MaxScanWithoutStructure (as the reader finds them)") {
    // three files of the library: 60,256 zero bytes between the ID3v2 tag and the first frame; the head of 16 KiB alone did not reach them, and
    // ag4_open refused a file that the reader reads (found by the comparison with AG3, M2.5)
    CHECK(probe_of(cat({id3v2(2208), zeros(60256), cbr(20, FrameSpec{})}), "mp3").container == Container::MpegAudio);
    CHECK(probe_of(cat({id3v2(2208), junk(200000), cbr(20, FrameSpec{})})).container == Container::MpegAudio);
    // not beyond the limit: the same budget as the reader
    Limits small = Limits::defaults();
    small.max_scan_without_structure = 64 * 1024;
    const Bytes distant = cat({junk(100000), cbr(20, FrameSpec{})});
    MemorySource src(distant);
    CHECK(probe(src, "mp3", small).container == Container::Unknown);
    // a file without frames: the search ends at the limit, it does not read the whole file
    const Bytes none = junk(3 * 1024 * 1024);
    MemorySource mem(none);
    CountingSource counting(mem);
    CHECK(probe(counting, "mp3", Limits::defaults()).container == Container::Unknown);
    CHECK(counting.bytes() <= Limits::defaults().max_scan_without_structure + 2 * 16 * 1024);
}

TEST_CASE("probe: the extension is a hint that never overrides a unique signature") {
    CHECK(probe_of(cat({text("fLaC"), zeros(100)}), "mp3").container == Container::Flac);
    CHECK(probe_of(cat({text("fLaC"), zeros(100)}), "mp3").confidence == 100);
    CHECK(probe_of(cbr(20, FrameSpec{}), "flac").confidence == 70);
    CHECK(probe_of(cbr(20, FrameSpec{}), ".MP3").confidence == 100);
}

TEST_CASE("probe: Monkey's Audio behind junk only for the extensions ape and apl (M2.6e deviation 3)") {
    namespace apeb = testsupport::apeb;
    const Bytes ape = apeb::build(apeb::Spec{}).bytes;
    const Bytes junked = cat({junk(1000, 7), ape});
    for (const std::string_view ext : {"ape", "apl", "APE", "Apl", ".ape"}) {
        CAPTURE(ext);
        const FormatInfo f = probe_of(junked, ext);
        CHECK(f.container == Container::MonkeysAudio);
        CHECK(f.codec == Codec::Ape);
        CHECK(f.confidence == 90);   // a scan guided by the extension, not a signature at the start
    }
    // other extensions and none: no scan, as before
    for (const std::string_view ext : {"mp3", "", "wv", "apex", "pe"}) {
        CAPTURE(ext);
        CHECK(probe_of(junked, ext).container == Container::Unknown);
    }
    // behind a valid ID3v2 tag and junk; an old-format file
    CHECK(probe_of(cat({id3v2(300), junk(50, 3), ape}), "ape").container == Container::MonkeysAudio);
    apeb::Spec old;
    old.version = 3900;
    CHECK(probe_of(cat({zeros(4096), apeb::build(old).bytes}), "ape").container == Container::MonkeysAudio);
    // the magic at the start is a unique signature whatever the extension (and whatever the version: the reader decides, Decision 1)
    CHECK(probe_of(ape, "mp3").confidence == 100);
    // a RIFF/WAVE header in front stays a WAV file
    CHECK(probe_of(cat({text("RIFF"), zeros(4), text("WAVE"), zeros(100), ape}), "ape").container == Container::Wav);
}

TEST_CASE("probe: the Monkey's Audio scan skips a false magic and is bounded by MaxScanWithoutStructure") {
    namespace apeb = testsupport::apeb;
    const Bytes ape = apeb::build(apeb::Spec{}).bytes;
    // "MAC " followed by a version outside 3800..3990 does not count: the scan goes on to the real one
    for (const uint32_t version : {0u, 3799u, 3991u, 4000u}) {
        CAPTURE(version);
        const Bytes false_magic = cat({text("xxxxMAC "), Bytes{static_cast<std::byte>(version & 0xFF), static_cast<std::byte>(version >> 8)}, junk(60, 9)});
        CHECK(probe_of(cat({false_magic, ape}), "ape").container == Container::MonkeysAudio);
        CHECK(probe_of(false_magic, "ape").container == Container::Unknown);   // a false magic alone is nothing
    }
    // the boundaries of the version are candidates
    for (const uint32_t version : {3800u, 3990u}) {
        const Bytes magic = cat({junk(10, 2), text("MAC "), Bytes{static_cast<std::byte>(version & 0xFF), static_cast<std::byte>(version >> 8)}, zeros(100)});
        CHECK(probe_of(magic, "ape").container == Container::MonkeysAudio);
    }
    // the bound: 1 MiB (the default) of junk is searched, more is not
    const uint64_t limit = Limits::defaults().max_scan_without_structure;
    REQUIRE(limit == 1024 * 1024);
    CHECK(probe_of(cat({junk(limit - 100, 4), ape}), "ape").container == Container::MonkeysAudio);
    CHECK(probe_of(cat({junk(limit, 4), ape}), "ape").container == Container::MonkeysAudio);
    CHECK(probe_of(cat({junk(limit + 1, 4), ape}), "ape").container == Container::Unknown);
    CHECK(probe_of(cat({junk(limit + 100, 5), ape}), "ape").container == Container::Unknown);
    // the scan does not read beyond its window
    const Bytes none = junk(3 * 1024 * 1024, 6);
    MemorySource mem(none);
    CountingSource counting(mem);
    CHECK(probe(counting, "ape", Limits::defaults()).container == Container::Unknown);
    CHECK(counting.bytes() <= 2 * (limit + 2 * 64 * 1024));   // the MPEG search and the Monkey's Audio scan, each within the window
}

TEST_CASE("probe: nothing matches") {
    const FormatInfo random = probe_of(junk_with_syncs(20000, 4));
    CHECK(random.container == Container::Unknown);
    CHECK(random.confidence == 0);
    CHECK(probe_of(Bytes{}).container == Container::Unknown);
    CHECK(probe_of(text("fLa")).container == Container::Unknown);
    CHECK(probe_of(cbr(2, FrameSpec{})).container == Container::Unknown);   // two frames are no run
}

TEST_CASE("probe: reads the head only") {
    const Bytes data = cat({id3v2(3000), cbr(5000, FrameSpec{}), id3v1()});
    MemorySource mem(data);
    CountingSource counting(mem);
    (void)probe(counting, "mp3", Limits::defaults());
    CHECK(counting.calls() <= 2);
    CHECK(counting.bytes() <= 2 * 16 * 1024);   // never the end of the file
}

TEST_CASE("extension_of") {
    CHECK(extension_of("C:\\Musik\\a.b\\song.MP3") == "MP3");
    CHECK(extension_of("/music/a.b/song") == "");
    CHECK(extension_of("song.tar.mp3") == "mp3");
    CHECK(extension_of("") == "");
}

TEST_CASE("ag4_probe: through the C API, with a file and with custom I/O") {
    TempDir dir;
    const fs::path file = dir.path() / "song.mp3";
    write_file(file, cbr(50, FrameSpec{}));
    ag4_identity id{};
    id.struct_size = sizeof id;
    REQUIRE(ag4_probe(utf8(file).c_str(), nullptr, &id, nullptr) == AG4_OK);
    CHECK(id.struct_size == static_cast<int32_t>(sizeof id));
    CHECK(id.container == AG4_CONTAINER_MPEG_AUDIO);
    CHECK(id.codec == AG4_CODEC_MP3);
    CHECK(id.version == 10);
    CHECK(id.layer == 3);
    CHECK(id.confidence == 100);
    CHECK(id.profile == 0);

    ag4_error* err = nullptr;
    CHECK(ag4_probe(utf8(dir.path() / "missing.mp3").c_str(), nullptr, &id, &err) == AG4_NOT_FOUND);
    CHECK(err != nullptr);
    ag4_error_free(err);

    ag4_identity small{};
    small.struct_size = 8;
    CHECK(ag4_probe(utf8(file).c_str(), nullptr, &small, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_probe(utf8(file).c_str(), nullptr, nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_probe(utf8(dir.path()).c_str(), nullptr, &id, nullptr) == AG4_NOT_REGULAR_FILE);
    CHECK(ag4_probe(nullptr, nullptr, &id, nullptr) == AG4_INVALID_ARGUMENT);

    Stream stream{cat({text("fLaC"), zeros(100)})};
    ag4_io io{};
    io.struct_size = sizeof io;
    io.user = &stream;
    io.size = &stream_size;
    io.read_at = &stream_read;
    io.extension_hint = ".flac";
    ag4_call_options options{};
    options.struct_size = sizeof options;
    options.io = &io;
    ag4_identity from_io{};
    from_io.struct_size = sizeof from_io;
    REQUIRE(ag4_probe(utf8(file).c_str(), &options, &from_io, nullptr) == AG4_OK);   // the custom I/O wins over the path
    CHECK(from_io.container == AG4_CONTAINER_FLAC);
    REQUIRE(ag4_probe(nullptr, &options, &from_io, nullptr) == AG4_OK);
    CHECK(from_io.container == AG4_CONTAINER_FLAC);

    // nothing matches: Ok, Unknown, confidence 0
    const fs::path zero = dir.path() / "zero.bin";
    write_file(zero, zeros(4096));
    REQUIRE(ag4_probe(utf8(zero).c_str(), nullptr, &id, nullptr) == AG4_OK);
    CHECK(id.container == AG4_CONTAINER_UNKNOWN);
    CHECK(id.confidence == 0);
}

// ---- M2.6h: AAC behind junk and short files, only with the extension (owner's decisions D1 and D2, 2026-10-25)

namespace {

// `n` ADTS frames of 300 bytes (44.1 kHz stereo).
Bytes adts_frames(size_t n, uint32_t length = 300) {
    Bytes b;
    for (size_t i = 0; i < n; ++i) append(b, adts(length));
    return b;
}

// An ID3v2.3 tag of `payload` bytes whose header says `declared` bytes.
Bytes id3v2_declaring(size_t payload, size_t declared) {
    Bytes t = id3v2(payload, false);
    t[6] = static_cast<std::byte>((declared >> 21) & 0x7F);
    t[7] = static_cast<std::byte>((declared >> 14) & 0x7F);
    t[8] = static_cast<std::byte>((declared >> 7) & 0x7F);
    t[9] = static_cast<std::byte>(declared & 0x7F);
    return t;
}

// An ADTS frame whose sampling frequency index is the reserved 13.
Bytes adts_reserved_rate(uint32_t length = 300) {
    Bytes b = adts(length);
    b[2] = static_cast<std::byte>((1u << 6) | (13u << 2));
    return b;
}

// The first `n` bytes of an ADTS frame.
Bytes adts_cut(size_t n) {
    const Bytes f = adts(300);
    return Bytes(f.begin(), f.begin() + static_cast<std::ptrdiff_t>(n));
}

// D6: the three extensions each accept both kinds, ADTS frames and the ADIF magic
const char* const kAacExtensions[] = {"aac", "AAC", ".aac", "Aac", "adts", "ADTS", ".adts", ".AdTs", "adif", "ADIF", ".Adif", ".ADIF"};
const char* const kOtherExtensions[] = {"", ".", "mp3", "wv", "aacx", "ac", "aa", "adt", "adtss", "adifs", "m4a", "ape", "flac", "ogg"};

}  // namespace

TEST_CASE("probe: the AAC extensions: aac, adts and adif, in any case, with or without a dot (D6)") {
    for (const char* e : kAacExtensions) {
        CAPTURE(e);
        CHECK(is_aac_extension(e));
    }
    for (const char* e : {"", ".", "..aac", "aac ", " aac", "aacx", "xaac", "ac", "adt", "adtss", "adifs", "xadif", "..adif", "mp3", "m4a"}) {
        CAPTURE(e);
        CHECK_FALSE(is_aac_extension(e));
    }
}

TEST_CASE("probe: ADTS behind junk that is no tag, only for the extensions aac and adts (D1)") {
    const Bytes stream = adts_frames(5);
    const std::vector<Bytes> files = {
        cat({junk(1000, 7), stream}),                              // junk (b_junk_before_first_frame)
        cat({zeros(4096), stream}),                                // zeros
        cat({id3v2(300), zeros(300), stream}),                     // stale zero padding behind a tag
        cat({id3v2(300), zeros(40), junk(77, 2), stream}),         // zeros and junk behind a tag
        cat({id3v2(300, false, 4), junk(10, 3), stream}),          // an ID3v2.4 tag and junk
        cat({id3v2(300), id3v2(200), zeros(100), stream}),         // two tags and zeros
    };
    for (size_t i = 0; i < files.size(); ++i) {
        CAPTURE(i);
        for (const char* ext : kAacExtensions) {
            CAPTURE(ext);
            const FormatInfo f = probe_of(files[i], ext);
            CHECK(f.container == Container::AacAdts);
            CHECK(f.codec == Codec::Aac);
            CHECK(f.confidence == 90);   // a scan guided by the extension, not a signature at the start
        }
        // without the extension (or with another) the probe stays as it was: no scan, no ADTS
        for (const char* ext : kOtherExtensions) {
            CAPTURE(ext);
            CHECK(probe_of(files[i], ext).container == Container::Unknown);
        }
    }
    // a chain directly behind the tags is certain whatever the extension (as before)
    CHECK(probe_of(cat({id3v2(300), stream}), "").confidence == 100);
    CHECK(probe_of(cat({id3v2(300), stream}), "mp3").container == Container::AacAdts);
    CHECK(probe_of(stream, "aac").confidence == 100);
}

TEST_CASE("probe: ADTS behind a tag whose size is wrong, or behind an invalid first frame (D1)") {
    const Bytes stream = adts_frames(6);
    // the tag says 50 bytes too many: it ends inside the first frame (c9_id3v24_size_plus50)
    const Bytes plus50 = cat({id3v2_declaring(200, 250), stream});
    // the tag says more bytes than the file has (c9_id3v23_size_past_end)
    const Bytes past_end = cat({id3v2_declaring(200, 100000), stream});
    // an invalid first frame (reserved sampling index 13) in front of valid ones (c12_sfi13_frame0)
    const Bytes sfi13 = cat({adts_reserved_rate(), stream});
    for (const Bytes& f : {plus50, past_end, sfi13}) {
        for (const char* ext : {"aac", ".ADTS", "adif"}) {
            CAPTURE(ext);
            CHECK(probe_of(f, ext).container == Container::AacAdts);
            CHECK(probe_of(f, ext).confidence == 90);
        }
        for (const char* ext : {"", "mp3", "wv"}) {
            CAPTURE(ext);
            CHECK(probe_of(f, ext).container == Container::Unknown);
        }
    }
    // the invalid frame alone is nothing, with the extension too
    CHECK(probe_of(adts_reserved_rate(), "aac").container == Container::Unknown);
    CHECK(probe_of(cat({adts_reserved_rate(), adts_reserved_rate()}), "aac").container == Container::Unknown);
}

TEST_CASE("probe: short ADTS files, one valid header directly behind the tags is enough with the extension (D2)") {
    const std::vector<Bytes> files = {
        adts_frames(1),                                            // c11_one_frame
        adts_frames(2),                                            // c11_two_frames
        cat({id3v2(300), adts_frames(1)}),                         // c11_one_frame_id3
        cat({adts_frames(1), zeros(400)}),                         // one frame and nothing that is a frame
        cat({adts_frames(2), id3v2(100), adts_frames(2)}),         // b_id3v2_inside_after_second_frame
        adts_cut(7),                                               // a cut file: the header alone
        cat({id3v2(300), adts_cut(7)}),
    };
    for (size_t i = 0; i < files.size(); ++i) {
        CAPTURE(i);
        for (const char* ext : kAacExtensions) {
            CAPTURE(ext);
            const FormatInfo f = probe_of(files[i], ext);
            CHECK(f.container == Container::AacAdts);
        }
        // the chain of three remains the rule without the extension (two frames and a start behind them are a chain of the old rule: file 1)
        for (const char* ext : kOtherExtensions) {
            CAPTURE(ext);
            CHECK((probe_of(files[i], ext).container == Container::AacAdts) == (i == 1));
        }
    }
    // one frame NOT directly behind the tags needs the chain, with the extension too
    CHECK(probe_of(cat({zeros(10), adts_frames(1)}), "aac").container == Container::Unknown);
    CHECK(probe_of(cat({zeros(10), adts_frames(2)}), "aac").container == Container::Unknown);
    CHECK(probe_of(cat({zeros(10), adts_frames(3)}), "aac").container == Container::AacAdts);
    CHECK(probe_of(cat({id3v2(300), zeros(1), adts_frames(1)}), "aac").container == Container::Unknown);
    // a chain whose frames differ in the fixed header is none
    Bytes other_rate = adts(300);
    other_rate[2] = static_cast<std::byte>((1u << 6) | (3u << 2));
    CHECK(probe_of(cat({zeros(10), adts(300), other_rate, adts(300)}), "aac").container == Container::Unknown);
    CHECK(probe_of(cat({zeros(10), adts(300), adts(300), other_rate}), "aac").container == Container::Unknown);
}

TEST_CASE("probe: ADIF behind junk for each of the three extensions (D1, D6)") {
    const Bytes adif = cat({text("ADIF"), zeros(100)});
    const Bytes junked = cat({junk(1000, 5), adif});
    for (const char* ext : kAacExtensions) {   // aac and adts accept the ADIF magic as adif accepts ADTS frames
        CAPTURE(ext);
        const FormatInfo f = probe_of(junked, ext);
        CHECK(f.container == Container::AacAdif);
        CHECK(f.codec == Codec::Aac);
        CHECK(f.confidence == 90);
        CHECK(probe_of(cat({id3v2(300), zeros(300), adif}), ext).container == Container::AacAdif);
    }
    for (const char* ext : {"", "mp3", "adifx", "wv"}) {
        CAPTURE(ext);
        CHECK(probe_of(junked, ext).container == Container::Unknown);
    }
    // the kinds mix freely with each extension (D6): ADTS frames behind junk and a single frame directly behind the tags are ADTS for adif too
    for (const char* ext : {"adif", ".ADIF", "aac", "adts"}) {
        CAPTURE(ext);
        CHECK(probe_of(cat({junk(1000, 7), adts_frames(5)}), ext).container == Container::AacAdts);
        CHECK(probe_of(adts_frames(1), ext).container == Container::AacAdts);
        CHECK(probe_of(cat({id3v2(300), adts_frames(1)}), ext).container == Container::AacAdts);
        CHECK(probe_of(cat({zeros(1), adts_frames(1)}), ext).container == Container::Unknown);   // one frame not directly behind the tags: no chain
    }
    // at the start the magic is unique whatever the extension
    CHECK(probe_of(adif, "mp3").confidence == 100);
}

// The chain of three frames when the end of the head (16 KiB) or of the file cuts the third header.  Only without an AAC extension is the chain decisive:
// with one, a valid header directly at the start is enough (D2).
TEST_CASE("probe: a chain of two whole frames and a cut third header") {
    const auto chain = [](std::initializer_list<uint32_t> lengths, const Bytes& tail) {
        Bytes b;
        for (const uint32_t l : lengths) append(b, adts(l));
        append(b, tail);
        return b;
    };
    const Bytes third = adts(300);
    const auto prefix = [&](size_t n) { return Bytes(third.begin(), third.begin() + static_cast<std::ptrdiff_t>(n)); };
    for (const char* ext : {"", "mp3", "ogg"}) {
        CAPTURE(ext);
        // the end at the end of the second frame (as before), and inside the third header with 1 to 6 bytes of it
        for (size_t n = 0; n <= 6; ++n) {
            CAPTURE(n);
            const FormatInfo f = probe_of(chain({300, 300}, prefix(n)), ext);
            CHECK(f.container == Container::AacAdts);
            CHECK(f.confidence == 100);
        }
        // a byte that is not what the header says is refused, at each of the 6 positions and for every length that holds it
        for (const size_t at_byte : {size_t{0}, size_t{1}, size_t{2}, size_t{3}}) {
            for (size_t n = at_byte + 1; n <= 6; ++n) {
                CAPTURE(at_byte, n);
                Bytes bad = prefix(n);
                if (at_byte == 0) bad[0] = std::byte{0xFE};
                if (at_byte == 1) bad[1] = std::byte{0xF3};                                   // layer bits 01
                if (at_byte == 2) bad[2] = static_cast<std::byte>((1u << 6) | (3u << 2));     // another sampling index
                if (at_byte == 3) bad[3] = static_cast<std::byte>(1u << 6);                   // another channel configuration
                CHECK(probe_of(chain({300, 300}, bad), ext).container == Container::Unknown);
            }
        }
        // the third header's frame length alone below 7 (channels as the others)
        Bytes short_len = prefix(6);
        short_len[3] = static_cast<std::byte>(2u << 6);
        short_len[4] = std::byte{0};
        short_len[5] = static_cast<std::byte>(6u << 5);   // length 6
        CHECK(probe_of(chain({300, 300}, short_len), ext).container == Container::Unknown);
        // the channel bit that lives in byte 2, and a reserved sampling index
        Bytes bad2 = prefix(3);
        bad2[2] = static_cast<std::byte>(static_cast<unsigned>(bad2[2]) | 1u);
        CHECK(probe_of(chain({300, 300}, bad2), ext).container == Container::Unknown);
        Bytes bad3 = prefix(3);
        bad3[2] = static_cast<std::byte>((1u << 6) | (13u << 2));
        CHECK(probe_of(chain({300, 300}, bad3), ext).container == Container::Unknown);
        // a whole third header is judged as before
        CHECK(probe_of(chain({300, 300, 300}, Bytes{}), ext).container == Container::AacAdts);
        CHECK(probe_of(chain({300, 300}, adts_reserved_rate()), ext).container == Container::Unknown);
        // one whole frame and a cut second header is no chain
        CHECK(probe_of(chain({300}, prefix(3)), ext).container == Container::Unknown);
        CHECK(probe_of(chain({300}, prefix(6)), ext).container == Container::Unknown);
    }
    // the real case: frames of 8191 bytes in a file much longer than the head of 16 KiB; the head holds two frames and 2 bytes of the third header
    // (b_frame_length_max_8191), or 3 to 6 bytes when the second frame is shorter; the chain is certain (confidence 100) with every extension
    for (const char* ext : {"", "mp3", "aac", "adif"}) {
        CAPTURE(ext);
        for (const uint32_t second : {8191u, 8190u, 8189u, 8188u, 8187u}) {
            CAPTURE(second);
            const FormatInfo r = probe_of(chain({8191, second}, cat({adts(300), adts_frames(60, 8191)})), ext);
            CHECK(r.container == Container::AacAdts);
            CHECK(r.confidence == 100);
        }
        // behind a tag as well
        CHECK(probe_of(cat({id3v2(300), chain({8191, 8191}, adts_frames(3, 8191))}), ext).confidence == 100);
    }
    for (const char* ext : {"", "mp3"}) {
        CAPTURE(ext);
        // the 2 bytes of the third header that are in the head must match: a wrong sync byte, a wrong layer
        Bytes bad = chain({8191, 8191}, adts_frames(3, 8191));
        bad[2 * 8191] = std::byte{0xFE};
        CHECK(probe_of(bad, ext).container == Container::Unknown);
        Bytes layer = chain({8191, 8191}, adts_frames(3, 8191));
        layer[2 * 8191 + 1] = std::byte{0xF3};
        CHECK(probe_of(layer, ext).container == Container::Unknown);
        // the file ends exactly at the end of the second frame
        CHECK(probe_of(chain({8191, 8191}, Bytes{}), ext).container == Container::AacAdts);
    }
}

TEST_CASE("probe: the AAC scan is bounded by MaxScanWithoutStructure and reads no more than that") {
    const Bytes stream = adts_frames(5);
    Limits limits = Limits::defaults();
    limits.max_scan_without_structure = 1000;
    for (const size_t skipped : {size_t{999}, size_t{1000}, size_t{1001}}) {
        CAPTURE(skipped);
        const Bytes f = cat({zeros(skipped), stream});
        MemorySource src(f);
        CHECK((probe(src, "aac", limits).container == Container::AacAdts) == (skipped <= 1000));
    }
    const Bytes adif = cat({junk(1000, 5), text("ADIF"), zeros(100)});
    MemorySource a(adif);
    CHECK(probe(a, "adif", limits).container == Container::AacAdif);
    const Bytes adif2 = cat({junk(1001, 5), text("ADIF"), zeros(100)});
    MemorySource a2(adif2);
    CHECK(probe(a2, "adif", limits).container == Container::Unknown);
    // the default limit, and a file without frames: the search ends at the limit, it does not read the whole file
    const uint64_t limit = Limits::defaults().max_scan_without_structure;
    REQUIRE(limit == 1024 * 1024);
    CHECK(probe_of(cat({zeros(limit), stream}), "aac").container == Container::AacAdts);
    CHECK(probe_of(cat({zeros(limit + 1), stream}), "aac").container == Container::Unknown);
    const Bytes none = junk(3 * 1024 * 1024, 6);
    MemorySource mem(none);
    CountingSource counting(mem);
    CHECK(probe(counting, "aac", Limits::defaults()).container == Container::Unknown);
    CHECK(counting.bytes() <= 2 * (limit + 2 * 64 * 1024));
    // a limit of 0 still finds a header directly behind the tags
    limits.max_scan_without_structure = 0;
    MemorySource direct(stream);
    CHECK(probe(direct, "aac", limits).container == Container::AacAdts);
}

TEST_CASE("probe: the AAC extension is no false positive: other formats stay what they are, random data is nothing") {
    const Bytes mp3 = cbr(20, FrameSpec{});
    const Bytes m4a = cat({be32(24), text("ftypM4A "), zeros(100)});
    for (const char* ext : {"aac", "adts", "adif", ".AAC"}) {
        CAPTURE(ext);
        CHECK(probe_of(mp3, ext).container == Container::MpegAudio);
        CHECK(probe_of(cat({id3v2(300), mp3}), ext).container == Container::MpegAudio);
        CHECK(probe_of(cat({junk(1000, 3), mp3}), ext).container == Container::MpegAudio);
        CHECK(probe_of(m4a, ext).container == Container::Mp4);
        CHECK(probe_of(cat({text("fLaC"), zeros(100)}), ext).container == Container::Flac);
        CHECK(probe_of(cat({text("RIFF"), zeros(4), text("WAVE"), zeros(100)}), ext).container == Container::Wav);
        CHECK(probe_of(ogg("\x01vorbis"), ext).container == Container::Ogg);
        CHECK(probe_of(cat({text("MAC "), zeros(100)}), ext).container == Container::MonkeysAudio);
        CHECK(probe_of(cat({text("wvpk"), zeros(100)}), ext).container == Container::WavPack);
        // nothing: random data, zeros, text, an empty file
        CHECK(probe_of(cat({zeros(1), junk_with_syncs(100000, 4)}), ext).container == Container::Unknown);
        CHECK(probe_of(junk(100000, 9), ext).container == Container::Unknown);
        CHECK(probe_of(zeros(100000), ext).container == Container::Unknown);
        CHECK(probe_of(text("This is not audio at all, it is a letter to a friend."), ext).container == Container::Unknown);
        CHECK(probe_of(Bytes{}, ext).container == Container::Unknown);
        CHECK(probe_of(Bytes{std::byte{0xFF}}, ext).container == Container::Unknown);
        CHECK(probe_of(id3v2(300), ext).container == Container::Unknown);   // a tag alone
    }
    // a Monkey's Audio scan still works for its own extensions
    namespace apeb = testsupport::apeb;
    CHECK(probe_of(cat({junk(1000, 7), apeb::build(apeb::Spec{}).bytes}), "ape").container == Container::MonkeysAudio);
}

TEST_CASE("ag4_probe: the extension of the path guides the AAC scan") {
    TempDir dir;
    const Bytes junked = cat({id3v2(300), zeros(300), adts_frames(5)});
    ag4_identity id{};
    id.struct_size = sizeof id;
    for (const char* name : {"song.aac", "SONG.AAC", "song.adts", "song.adif", "SONG.ADIF"}) {   // D6: adif accepts ADTS too
        CAPTURE(name);
        const fs::path p = dir.path() / name;
        write_file(p, junked);
        id.container = AG4_CONTAINER_UNKNOWN;
        REQUIRE(ag4_probe(utf8(p).c_str(), nullptr, &id, nullptr) == AG4_OK);
        CHECK(id.container == AG4_CONTAINER_AAC_ADTS);
        CHECK(id.codec == AG4_CODEC_AAC);
        CHECK(id.confidence == 90);
    }
    const Bytes junked_adif = cat({id3v2(300), zeros(300), text("ADIF"), zeros(60)});
    for (const char* name : {"song.adif", "song.aac", "song.adts"}) {   // D6: aac and adts accept the ADIF magic too
        CAPTURE(name);
        const fs::path p = dir.path() / name;
        write_file(p, junked_adif);
        id.container = AG4_CONTAINER_UNKNOWN;
        REQUIRE(ag4_probe(utf8(p).c_str(), nullptr, &id, nullptr) == AG4_OK);
        CHECK(id.container == AG4_CONTAINER_AAC_ADIF);
        CHECK(id.confidence == 90);
    }
    for (const char* name : {"song.bin", "song", "song.mp3"}) {
        CAPTURE(name);
        const fs::path p = dir.path() / name;
        write_file(p, junked);
        REQUIRE(ag4_probe(utf8(p).c_str(), nullptr, &id, nullptr) == AG4_OK);
        CHECK(id.container == AG4_CONTAINER_UNKNOWN);
    }
}
