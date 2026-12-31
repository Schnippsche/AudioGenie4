// SPDX-License-Identifier: LGPL-2.1-or-later
// The MP4 reader (M2.6c Task 8) on files of the builder (tests/support/mp4_builder.hpp, written from docs/formats/mp4-sources.md and checked
// against ffprobe and mutagen by tools/check/mp4_reference.py --selftest).  Every expected value comes from the parameters the builder was given
// or from its manifest (the sample ranges in sample order, the tags, the chapters), never from the reader.  Every model is checked for a
// consistent layout that covers every byte, consistent tags and valid ranges, and so are the exact ranges.  One test case (or more) per decision of
// the plan docs/formats/mp4.md and per point the earlier tasks left to the reader.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/mp4_reader.hpp"
#include "formats/probe.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "support/mp4_builder.hpp"
#include "tags/fields.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace mb = testsupport::mp4b;
namespace tr = testsupport::mp4b::tracks;
using ag4::ByteRange;
using ag4::ChannelMode;
using ag4::Codec;
using ag4::Container;
using ag4::Field;
using ag4::FileModel;
using ag4::ItemKind;
using ag4::LayoutNode;
using ag4::Severity;
using ag4::TagType;
using ag4::Understanding;
using Bytes = mb::Bytes;

namespace {

void check_model(const FileModel& m, uint64_t size) {
    CHECK(ag4::layout_is_consistent(m.layout, size));
    CHECK(ag4::layout_covered_bytes(m.layout) == size);
    CHECK(ag4::tags_consistent(m, size));
    CHECK(ag4::ranges_valid(m.audio_ranges, size));
    CHECK(m.audio_ranges.in_sample_order);
}

FileModel read(const Bytes& b, const ag4::ReaderOptions& o = {}) {
    const ag4::MemorySource s(b);
    FileModel m = ag4::read_mp4(s, o);
    check_model(m, b.size());
    return m;
}

int status_of(const std::function<void()>& f) {
    try {
        f();
    } catch (const ag4::Failure& e) {
        return e.status();
    }
    return 0;
}

int read_status(const Bytes& b, const ag4::ReaderOptions& o = {}) {
    return status_of([&] { (void)read(b, o); });
}

ag4::AudioRanges exact(const Bytes& b, const FileModel& m, const ag4::Limits& l = {}) {
    const ag4::MemorySource s(b);
    const ag4::AudioRanges r = ag4::compute_mp4_audio_ranges(s, m, l);
    CHECK(r.exact);
    CHECK(r.in_sample_order);
    CHECK(ag4::ranges_valid(r, b.size()));
    return r;
}

int exact_status(const Bytes& b, const FileModel& m, const ag4::Limits& l = {}) {
    const ag4::MemorySource s(b);
    return status_of([&] { (void)ag4::compute_mp4_audio_ranges(s, m, l); });
}

// The ranges the manifest promises for the digest (Decision 7): the soun tracks with their data in the file in track ID order, adjacent ranges joined.
std::vector<ByteRange> promised(const mb::Manifest& m) {
    std::vector<const mb::ManifestTrack*> tracks;
    for (const mb::ManifestTrack& t : m.tracks)
        if (t.handler == "soun" && t.data_self) tracks.push_back(&t);
    std::stable_sort(tracks.begin(), tracks.end(), [](const mb::ManifestTrack* a, const mb::ManifestTrack* b) { return a->id < b->id; });
    std::vector<ByteRange> out;
    for (const mb::ManifestTrack* t : tracks)
        for (const mb::Range& r : t->ranges) {
            if (!out.empty() && out.back().end() == r.offset) out.back().length += r.size;
            else out.push_back({r.offset, r.size});
        }
    return out;
}

bool same(const std::vector<ByteRange>& a, const std::vector<ByteRange>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].offset != b[i].offset || a[i].length != b[i].length) return false;
    return true;
}

bool has(const FileModel& m, Severity s, std::string_view text) {
    for (const ag4::Diagnostic& d : m.diagnostics.entries())
        if (d.severity == s && d.text.find(text) != std::string::npos) return true;
    return false;
}

std::string field(const FileModel& m, Field f) {
    const std::vector<std::string> v = ag4::field_values(m, f);
    return v.empty() ? std::string() : v.front();
}

const ag4::TagInstance* tag_of(const FileModel& m, TagType t, size_t nth = 0) {
    for (const ag4::TagInstance& tag : m.tags)
        if (tag.type == t && nth-- == 0) return &tag;
    return nullptr;
}

size_t count_tags(const FileModel& m, TagType t) {
    return static_cast<size_t>(std::count_if(m.tags.begin(), m.tags.end(), [&](const ag4::TagInstance& x) { return x.type == t; }));
}

const LayoutNode* node(const LayoutNode& root, std::string_view name) {
    for (const LayoutNode& c : root.children)
        if (c.name == name) return &c;
    return nullptr;
}

mb::MovieSpec movie(std::vector<mb::TrackSpec> tracks) {
    mb::MovieSpec s;
    s.tracks = std::move(tracks);
    return s;
}

mb::MovieSpec qt_movie(std::vector<mb::TrackSpec> tracks) {
    mb::MovieSpec s = movie(std::move(tracks));
    s.ftyp = mb::FtypSpec{"qt  ", 0x20050300, {"qt  "}};
    return s;
}

// Every file of a test: the model is consistent, the exact ranges are the manifest's.
FileModel read_and_check(const mb::Built& b) {
    FileModel m = read(b.bytes);
    CHECK(same(exact(b.bytes, m).ranges, promised(b.manifest)));
    return m;
}

uint32_t cc4(const char (&s)[5]) { return mb::fourcc(std::string_view(s, 4)); }

// The offset of the n-th occurrence of a box type (the 4 bytes of the type) in the file.
size_t find_type(const Bytes& b, std::string_view type, size_t nth = 0) {
    for (size_t i = 4; i + 4 <= b.size(); ++i)
        if (std::memcmp(b.data() + i, type.data(), 4) == 0 && nth-- == 0) return i;
    FAIL("box type not found");
    return 0;
}

void put32(Bytes& b, size_t at, uint32_t v) {
    for (int k = 0; k < 4; ++k) b[at + static_cast<size_t>(k)] = static_cast<std::byte>((v >> (24 - 8 * k)) & 0xFF);
}
uint32_t get32(const Bytes& b, size_t at) {
    uint32_t v = 0;
    for (int k = 0; k < 4; ++k) v = (v << 8) | static_cast<uint32_t>(b[at + static_cast<size_t>(k)]);
    return v;
}

tr::Aac aac_lc(unsigned frames = 20) {
    tr::Aac a;
    a.frames = frames;
    return a;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------------------------
// Decision 2: identity; Decision 3: codecs
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("mp4 reader: AAC LC in an M4A file (identity, properties, ranges)", "[mp4]") {
    const mb::Built b = mb::file_of(movie({tr::aac(aac_lc())}));
    const FileModel m = read_and_check(b);
    CHECK(m.format.container == Container::Mp4);
    CHECK(m.format.codec == Codec::Aac);
    CHECK(m.format.raw_codec_id == cc4("mp4a"));
    CHECK(m.format.version == cc4("M4A "));
    CHECK(m.format.profile == 2);
    CHECK(m.format.confidence == 100);
    CHECK(m.audio.sample_rate == 44100);
    CHECK(m.audio.channels == 2);
    CHECK(m.audio.mode == ChannelMode::Stereo);
    CHECK(m.audio.bits_per_sample == 0);
    CHECK(m.audio.samples == 20 * 1024);
    CHECK(m.audio.samples_exact);
    CHECK(m.audio.bitrate_nominal == 12000);                           // esds avgBitrate
    CHECK(m.audio.bitrate_average == 20 * 6 * 8 * 44100 / (20 * 1024));   // 20 frames of 6 bytes over 20480 samples
    CHECK_FALSE(m.audio.vbr);
    CHECK(m.audio.encoder_delay == 0);
    CHECK(m.audio.encoder_padding == 0);
    // the analysis gives the mdat payload (not exact)
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK_FALSE(m.audio_ranges.exact);
    const LayoutNode* mdat = node(m.layout, "mdat");
    REQUIRE(mdat != nullptr);
    CHECK(m.audio_ranges.ranges[0].offset == mdat->range.offset + 8);
    CHECK(m.audio_ranges.ranges[0].length == mdat->range.length - 8);
    REQUIRE(m.layout.children.size() == 3);
    CHECK(m.layout.children[0].name == "ftyp");
    CHECK(m.layout.children[1].name == "moov");
    CHECK(m.layout.children[2].name == "mdat");
    CHECK(m.diagnostics.entries().empty());
}

TEST_CASE("mp4 reader: HE-AAC and HE-AAC v2 report the output rate and the signalled profile", "[mp4]") {
    tr::Aac he = aac_lc();
    he.config.rate = 22050;
    he.config.sbr = true;
    he.config.ext_rate = 44100;
    he.config.signalling = mb::AscSignalling::Hierarchical;
    he.rate = 44100;            // the media timescale: the output rate
    he.frame_duration = 2048;   // 1024 core samples are 2048 output samples
    const FileModel m = read_and_check(mb::file_of(movie({tr::aac(he)})));
    CHECK(m.format.codec == Codec::Aac);
    CHECK(m.format.profile == 5);
    CHECK(m.audio.sample_rate == 44100);
    CHECK(m.audio.samples == 20 * 2048);
    CHECK(m.audio.samples_exact);

    tr::Aac v2 = he;
    v2.config.ps = true;
    v2.config.channel_config = 1;
    v2.channels = 1;
    const FileModel n = read_and_check(mb::file_of(movie({tr::aac(v2)})));
    CHECK(n.format.profile == 29);
    CHECK(n.audio.channels == 2);   // PS: two output channels from one
    CHECK(n.audio.sample_rate == 44100);
}

TEST_CASE("mp4 reader: the codecs of Decision 3 with rate, channels and bits from the configuration", "[mp4]") {
    struct Case {
        const char* name;
        mb::MovieSpec spec;
        Codec codec;
        uint32_t raw;
        uint32_t rate;
        unsigned channels;
        unsigned bits;
        uint64_t samples;
    };
    tr::Alac alac;
    tr::Alac alac_qt;
    alac_qt.quicktime_form = true;
    tr::Flac flac;
    tr::Pcm twos;              // QuickTime v0, big endian 16 bit
    tr::Pcm sowt1;
    sowt1.format = "sowt";
    sowt1.qt_version = 1;
    tr::Pcm in24;
    in24.format = "in24";
    in24.bits = 24;
    in24.qt_version = 1;
    tr::Pcm fl32;
    fl32.format = "fl32";
    fl32.bits = 32;
    fl32.qt_version = 1;
    tr::Pcm lpcm;
    lpcm.format = "lpcm";
    lpcm.qt_version = 2;
    lpcm.little_endian = true;
    tr::Pcm raw8;
    raw8.format = "raw ";
    raw8.bits = 8;
    raw8.channels = 1;
    tr::Pcm iso_twos;
    iso_twos.iso = true;
    testsupport::mpegb::FrameSpec mp3;
    mb::Dac3 dac3;   // 48 kHz, acmod 7 (3/2) + LFE, 384 kbit/s
    const std::vector<Case> cases = {
        {"alac", movie({tr::alac(alac)}), Codec::Alac, cc4("alac"), 44100, 2, 16, 10000},
        {"alac in wave", qt_movie({tr::alac(alac_qt)}), Codec::Alac, cc4("alac"), 44100, 2, 16, 10000},
        {"flac", movie({tr::flac(flac)}), Codec::Flac, cc4("fLaC"), 44100, 2, 16, 12000},
        {"opus", movie({tr::opus(mb::Dops{})}), Codec::Opus, cc4("Opus"), 48000, 2, 0, 10 * 960},
        {"ac-3", movie({tr::ac3(dac3)}), Codec::Ac3, cc4("ac-3"), 48000, 6, 0, 10 * 1536},
        {"ec-3", movie({tr::eac3(640, {mb::Dec3Sub{}}, 48000, 6)}), Codec::Eac3, cc4("ec-3"), 48000, 6, 0, 10 * 1536},
        {"mp3 in mp4a", movie({tr::mp3_esds(mp3, 10)}), Codec::Mp3, cc4("mp4a"), 44100, 2, 0, 10 * 1152},
        {".mp3", qt_movie({tr::mp3_qt(mp3, 10)}), Codec::Mp3, cc4(".mp3"), 44100, 2, 0, 10 * 1152},
        {"twos v0", qt_movie({tr::pcm(twos)}), Codec::Pcm, cc4("twos"), 44100, 2, 16, 3000},
        {"sowt v1", qt_movie({tr::pcm(sowt1)}), Codec::Pcm, cc4("sowt"), 44100, 2, 16, 3000},
        {"in24 v1", qt_movie({tr::pcm(in24)}), Codec::Pcm, cc4("in24"), 44100, 2, 24, 3000},
        {"fl32 v1", qt_movie({tr::pcm(fl32)}), Codec::PcmFloat, cc4("fl32"), 44100, 2, 32, 3000},
        {"lpcm v2", qt_movie({tr::pcm(lpcm)}), Codec::Pcm, cc4("lpcm"), 44100, 2, 16, 3000},
        {"raw  v0", qt_movie({tr::pcm(raw8)}), Codec::Pcm, cc4("raw "), 44100, 1, 8, 3000},
        {"twos in an ISO file", movie({tr::pcm(iso_twos)}), Codec::Pcm, cc4("twos"), 44100, 2, 16, 3000},
    };
    for (const Case& c : cases) {
        CAPTURE(c.name);
        const mb::Built b = mb::file_of(c.spec);
        const FileModel m = read_and_check(b);
        CHECK(m.format.codec == c.codec);
        CHECK(m.format.raw_codec_id == c.raw);
        CHECK(m.format.profile == 0);
        CHECK(m.audio.sample_rate == c.rate);
        CHECK(m.audio.channels == c.channels);
        CHECK(m.audio.bits_per_sample == c.bits);
        CHECK(m.audio.samples == c.samples);
        CHECK(m.audio.samples_exact);
    }
    // QTFF: formats above 16 bits store 16 in the sample size of the entry; in24 is 24 bits whatever the field says
    Bytes x = mb::file_of(qt_movie({tr::pcm(in24)})).bytes;
    const size_t entry = find_type(x, "in24");
    REQUIRE(x[entry + 23] == std::byte{24});
    x[entry + 23] = std::byte{16};
    CHECK(read(x).audio.bits_per_sample == 24);
    // 12-bit twos: the sample size of the entry, not whole bytes
    tr::Pcm twelve;
    Bytes y = mb::file_of(qt_movie({tr::pcm(twelve)})).bytes;
    y[find_type(y, "twos") + 23] = std::byte{12};
    CHECK(read(y).audio.bits_per_sample == 12);
}

TEST_CASE("mp4 reader: nominal bit rates of the configurations, the average from the sample sizes, VBR when they differ", "[mp4]") {
    mb::Dac3 dac3;   // bit_rate_code 14: 384 kbit/s (ETSI TS 102 366 F.4.1)
    CHECK(read_and_check(mb::file_of(movie({tr::ac3(dac3)}))).audio.bitrate_nominal == 384000);
    CHECK(read_and_check(mb::file_of(movie({tr::eac3(640, {mb::Dec3Sub{}}, 48000, 6)}))).audio.bitrate_nominal == 640000);
    tr::Pcm twos;
    const FileModel pcm = read_and_check(mb::file_of(qt_movie({tr::pcm(twos)})));
    CHECK(pcm.audio.bitrate_average == 44100 * 2 * 16);
    CHECK_FALSE(pcm.audio.vbr);
    // AAC with one frame a byte longer: the sizes differ
    mb::TrackSpec t = tr::aac(aac_lc());
    t.samples[3].data.push_back(std::byte{0});
    const FileModel vbr = read_and_check(mb::file_of(movie({t})));
    CHECK(vbr.audio.vbr);
    CHECK(vbr.audio.bitrate_average == (20 * 6 + 1) * 8 * 44100 / (20 * 1024));
    // a constant size in stsz is CBR
    mb::TrackSpec c = tr::aac(aac_lc());
    c.size_mode = mb::SizeMode::Constant;
    CHECK_FALSE(read_and_check(mb::file_of(movie({c}))).audio.vbr);
}

TEST_CASE("mp4 reader: an encrypted entry is the codec of its frma, with a warning", "[mp4]") {
    mb::TrackSpec t = tr::aac(aac_lc());
    mb::EsdsSpec e;
    e.decoder_specific_info = mb::asc(mb::Asc{});
    t.entries = {mb::audio_entry("enca", 2, 16, mb::rate_16_16(44100), mb::cat({mb::esds(e), mb::box("sinf", mb::frma("mp4a"))}))};
    const FileModel m = read_and_check(mb::file_of(movie({t})));
    CHECK(m.format.codec == Codec::Aac);
    CHECK(m.format.raw_codec_id == cc4("enca"));
    CHECK(has(m, Severity::Warning, "encrypted"));
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Point 3: QuickTime files without ftyp; the probe (Decision 2)
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("mp4 reader: a file without ftyp is a QuickTime movie: version 0, the sound description of version 1 read with its fields", "[mp4]") {
    tr::Pcm p;
    p.format = "in24";
    p.bits = 24;
    p.qt_version = 1;
    mb::MovieSpec spec = qt_movie({tr::pcm(p)});
    spec.ftyp.reset();
    const mb::Built b = mb::file_of(spec);
    const FileModel m = read_and_check(b);
    CHECK(m.format.container == Container::Mp4);
    CHECK(m.format.version == 0);
    CHECK(m.format.codec == Codec::Pcm);
    CHECK(m.audio.bits_per_sample == 24);
    CHECK(m.audio.channels == 2);
    CHECK(m.audio.samples == 3000);
    CHECK(has(m, Severity::Info, "no 'ftyp'"));
    // the entry was walked with the 16 bytes of version 1: its children start behind them, nothing is damaged
    CHECK_FALSE(has(m, Severity::Warning, ""));
    // the probe: a first box moov whose size fits, at confidence 90
    const ag4::MemorySource s(b.bytes);
    const ag4::FormatInfo f = ag4::probe(s, "mov", ag4::Limits{});
    CHECK(f.container == Container::Mp4);
    CHECK(f.confidence == 90);
    CHECK(f.version == 0);
}

TEST_CASE("mp4 probe: ftyp gives the major brand as the version; old files by a chain of boxes up to moov", "[mp4]") {
    const auto probe_of = [](const Bytes& b) {
        const ag4::MemorySource s(b);
        return ag4::probe(s, "", ag4::Limits{});
    };
    const mb::Built b = mb::file_of(movie({tr::aac(aac_lc())}));
    const ag4::FormatInfo f = probe_of(b.bytes);
    CHECK(f.container == Container::Mp4);
    CHECK(f.version == cc4("M4A "));
    CHECK(f.raw_codec_id == 0);    // the sample entry: known to the reader only
    CHECK(f.codec == Codec::Unknown);
    CHECK(f.confidence == 100);
    // without ftyp: mdat first, free, wide, then moov
    mb::MovieSpec spec = movie({tr::aac(aac_lc())});
    spec.ftyp.reset();
    spec.mdat_first = true;
    const mb::Built old = mb::file_of(spec);
    CHECK(probe_of(old.bytes).container == Container::Mp4);
    const Bytes lead = mb::cat({mb::box("wide"), mb::box("free", mb::zeros(20)), old.bytes});
    CHECK(probe_of(lead).container == Container::Mp4);
    // not a chain to moov: another first type, a size past the file, no moov
    CHECK(probe_of(mb::cat({mb::box("abcd", mb::zeros(20)), old.bytes})).container != Container::Mp4);
    Bytes past = lead;
    put32(past, 0, static_cast<uint32_t>(past.size() + 1));
    CHECK(probe_of(past).container != Container::Mp4);
    CHECK(probe_of(mb::cat({mb::box("free", mb::zeros(20)), mb::box("mdat", mb::zeros(40))})).container != Container::Mp4);
    // the moov must start within MaxScanWithoutStructure
    ag4::Limits l;
    l.max_scan_without_structure = 1024;
    const Bytes far = mb::cat({mb::box("free", mb::zeros(2000)), old.bytes});
    const ag4::MemorySource s(far);
    CHECK(ag4::probe(s, "", l).container != Container::Mp4);
    CHECK(ag4::probe(s, "", ag4::Limits{}).container == Container::Mp4);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Decision 4: the audio track
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("mp4 reader: the first enabled soun track with samples in track ID order; the others are info diagnostics", "[mp4]") {
    tr::Aac mono = aac_lc();
    mono.config.channel_config = 1;
    mono.channels = 1;
    mono.track_id = 2;
    tr::Aac stereo = aac_lc(10);
    stereo.track_id = 5;
    // file order 5, 2; track ID order 2, 5: the mono track
    const mb::Built b = mb::file_of(movie({tr::aac(stereo), tr::aac(mono)}));
    const FileModel m = read_and_check(b);
    CHECK(m.audio.channels == 1);
    CHECK(m.audio.samples == 20 * 1024);
    CHECK(has(m, Severity::Info, "a further audio track (5)"));
    // the digest: track 2 first, then track 5 (track ID order)
    REQUIRE(promised(b.manifest).size() == 2);
    // track 2 disabled: track 5
    mb::TrackSpec off = tr::aac(mono);
    off.tkhd_flags = 2;
    const FileModel n = read_and_check(mb::file_of(movie({tr::aac(stereo), off})));
    CHECK(n.audio.channels == 2);
    CHECK(n.audio.samples == 10 * 1024);
    // only disabled tracks: the first soun track (in track ID order)
    mb::TrackSpec off5 = tr::aac(stereo);
    off5.tkhd_flags = 0;
    const FileModel o = read_and_check(mb::file_of(movie({off5, off})));
    CHECK(o.audio.channels == 1);
}

TEST_CASE("mp4 reader: a file without a soun track is read with codec Unknown, no audio and a warning", "[mp4]") {
    mb::TrackSpec video;
    video.handler = "vide";
    video.timescale = 600;
    video.tkhd_width = 320;
    video.tkhd_height = 240;
    video.entries = {mb::box("avc1", mb::zeros(78))};
    for (int i = 0; i < 4; ++i) video.samples.push_back(mb::Sample{mb::zeros(50), 20});
    mb::MovieSpec spec = movie({video});
    spec.moov_extra = mb::udta({mb::itunes_meta({mb::text_item(mb::cc("nam"), "Silent film")})});
    const mb::Built b = mb::file_of(spec);
    const FileModel m = read(b.bytes);
    CHECK(m.format.container == Container::Mp4);
    CHECK(m.format.codec == Codec::Unknown);
    CHECK(m.audio.samples == 0);
    CHECK(m.audio_ranges.ranges.empty());
    CHECK(m.audio_ranges.exact);
    CHECK(has(m, Severity::Warning, "no audio track"));
    CHECK(field(m, Field::Title) == "Silent film");
    CHECK(exact(b.bytes, m).ranges.empty());
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Decision 5: duration, delay, padding
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("mp4 reader: the samples are the stts deltas converted to the rate, exact only when nothing is rounded", "[mp4]") {
    tr::Aac a = aac_lc();
    a.rate = 48000;                 // timescale 48000, rate 44100: 20480 * 44100 / 48000 = 18816 exactly
    const FileModel m = read_and_check(mb::file_of(movie({tr::aac(a)})));
    CHECK(m.audio.samples == 18816);
    CHECK(m.audio.samples_exact);
    a.rate = 90000;
    a.frame_duration = 2089;        // 41780 * 44100 / 90000 = 20472.2: rounded, not exact
    const FileModel n = read_and_check(mb::file_of(movie({tr::aac(a)})));
    CHECK(n.audio.samples == 20472);
    CHECK_FALSE(n.audio.samples_exact);
}

TEST_CASE("mp4 reader: encoder delay and padding from a single edit, else iTunSMPB, else the Opus pre-skip", "[mp4]") {
    // 20 frames = 20480 samples; the edit: media time 2112, 17640 samples valid (movie timescale 44100): padding 20480 - 2112 - 17640 = 728
    mb::TrackSpec t = tr::aac(aac_lc());
    t.edits = {mb::Edit{17640, 2112}};
    mb::MovieSpec spec = movie({t});
    spec.timescale = 44100;
    const FileModel m = read_and_check(mb::file_of(spec));
    CHECK(m.audio.encoder_delay == 2112);
    CHECK(m.audio.encoder_padding == 728);
    CHECK(m.audio.samples == 20480);   // the coded samples

    // the edit in a movie timescale of 1000 (400 ms = 17640 samples)
    mb::MovieSpec ms = movie({t});
    ms.tracks[0].edits = {mb::Edit{400, 2112}};
    const FileModel n = read_and_check(mb::file_of(ms));
    CHECK(n.audio.encoder_delay == 2112);
    CHECK(n.audio.encoder_padding == 728);

    // version 1 of elst
    mb::MovieSpec v1 = spec;
    v1.tracks[0].elst_version = 1;
    CHECK(read_and_check(mb::file_of(v1)).audio.encoder_delay == 2112);

    // media time 0, or two edits: no delay from the edit list; iTunSMPB then
    const mb::Part smpb = mb::freeform_text("com.apple.iTunes", "iTunSMPB", " 00000000 00000840 000001CA 0000000000004FBE 00000000 00000000");
    for (const std::vector<mb::Edit>& edits : {std::vector<mb::Edit>{mb::Edit{17640, 0}}, std::vector<mb::Edit>{mb::Edit{100, -1}, mb::Edit{17640, 2112}}}) {
        mb::MovieSpec s = spec;
        s.tracks[0].edits = edits;
        CHECK(read_and_check(mb::file_of(s)).audio.encoder_delay == 0);
        s.moov_extra = mb::udta({mb::itunes_meta({smpb})});
        const FileModel k = read_and_check(mb::file_of(s));
        CHECK(k.audio.encoder_delay == 0x840);
        CHECK(k.audio.encoder_padding == 0x1CA);
    }
    // the edit wins over iTunSMPB
    mb::MovieSpec both = spec;
    both.moov_extra = mb::udta({mb::itunes_meta({smpb})});
    CHECK(read_and_check(mb::file_of(both)).audio.encoder_padding == 728);
    // an iTunSMPB that is not hexadecimal: not used, info
    mb::MovieSpec bad = movie({tr::aac(aac_lc())});
    bad.moov_extra = mb::udta({mb::itunes_meta({mb::freeform_text("com.apple.iTunes", "iTunSMPB", " 0000 zz 1")})});
    const FileModel kb = read_and_check(mb::file_of(bad));
    CHECK(kb.audio.encoder_delay == 0);
    CHECK(has(kb, Severity::Info, "iTunSMPB"));

    // Opus: the pre-skip without an edit list, the edit when there is one
    mb::Dops d;
    d.pre_skip = 312;
    CHECK(read_and_check(mb::file_of(movie({tr::opus(d)}))).audio.encoder_delay == 312);
    mb::TrackSpec o = tr::opus(d);
    o.edits = {mb::Edit{8000, 400}};   // movie timescale 1000: 8000 ms is longer than the media: no padding, an info
    const FileModel op = read_and_check(mb::file_of(movie({o})));
    CHECK(op.audio.encoder_delay == 400);
    CHECK(op.audio.encoder_padding == 0);
    CHECK(has(op, Severity::Info, "behind the media"));
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Decision 6: layout and box rules
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("mp4 reader: every box a layout node, whatever the order and the size forms", "[mp4]") {
    for (int variant = 0; variant < 6; ++variant) {
        CAPTURE(variant);
        mb::MovieSpec spec = movie({tr::aac(aac_lc())});
        spec.mdat_first = variant == 1;
        spec.mdat_count = variant == 2 ? 3 : 1;
        spec.free_between = variant == 2;
        spec.mdat_large = variant == 3;
        spec.last_mdat_size0 = variant == 4;
        spec.tracks[0].use_co64 = variant == 5;
        spec.tracks[0].size_mode = variant == 5 ? mb::SizeMode::Stz2_8 : mb::SizeMode::Table;
        const mb::Built b = mb::file_of(spec);
        const FileModel m = read_and_check(b);
        CHECK(m.audio.samples == 20 * 1024);
        CHECK_FALSE(has(m, Severity::Warning, ""));
        size_t mdats = 0;
        for (const LayoutNode& n : m.layout.children) mdats += n.name == "mdat" ? 1 : 0;
        CHECK(mdats == spec.mdat_count);
        CHECK(m.audio_ranges.ranges.size() == spec.mdat_count);   // the payloads (the analysis)
    }
}

TEST_CASE("mp4 reader: bytes that do not fit end the walk of their container with a diagnostic", "[mp4]") {
    // three bytes behind the last box: trailing bytes
    mb::MovieSpec spec = movie({tr::aac(aac_lc())});
    spec.trailer = mb::bytes_of({1, 2, 3});
    const mb::Built b = mb::file_of(spec);
    const FileModel m = read_and_check(b);
    CHECK(m.layout.children.back().name == "trailing bytes");
    CHECK(has(m, Severity::Warning, "too few for a box header"));
    // the mdat cut by the end of the file: a damaged leaf; the samples behind the end are reported; the digest is refused
    const mb::Built full = mb::file_of(movie({tr::aac(aac_lc())}));
    const Bytes cut(full.bytes.begin(), full.bytes.end() - 20);
    const FileModel c = read(cut);
    CHECK(c.layout.children.back().state == Understanding::Damaged);
    CHECK(has(c, Severity::Warning, "left in the file"));
    CHECK(has(c, Severity::Warning, "cannot all be located"));
    CHECK(exact_status(cut, c) == AG4_INVALID_STRUCTURE);
}

TEST_CASE("mp4 reader: no moov is InvalidStructure; a second moov is a warning", "[mp4]") {
    CHECK(read_status(mb::cat({mb::ftyp("M4A ", 0, {"M4A "}), mb::box("mdat", mb::zeros(100))})) == AG4_INVALID_STRUCTURE);
    const mb::Built b = mb::file_of(movie({tr::aac(aac_lc())}));
    const size_t moov = find_type(b.bytes, "moov") - 4;
    const uint32_t moov_size = get32(b.bytes, moov);
    Bytes twice = b.bytes;
    twice.insert(twice.end(), b.bytes.begin() + static_cast<std::ptrdiff_t>(moov), b.bytes.begin() + static_cast<std::ptrdiff_t>(moov + moov_size));
    const FileModel m = read(twice);
    CHECK(has(m, Severity::Warning, "2 'moov' boxes"));
    CHECK(m.audio.samples == 20 * 1024);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Decision 7: the audio ranges in sample order
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("mp4 reader: the exact ranges are the samples in sample order, tracks in track ID order, adjacent ones joined", "[mp4]") {
    tr::Aac one = aac_lc();
    one.track_id = 7;
    tr::Aac two = aac_lc(13);
    two.track_id = 3;
    mb::MovieSpec spec = movie({tr::aac(one), tr::aac(two)});
    spec.interleave = true;   // chunks of the tracks round robin: track 3's ranges are not ascending against track 7's
    spec.mdat_count = 2;
    const mb::Built b = mb::file_of(spec);
    const FileModel m = read_and_check(b);
    const ag4::AudioRanges r = exact(b.bytes, m);
    REQUIRE(r.ranges.size() >= 2);
    // the first range is track 3's first chunk, which lies behind track 7's first chunk in the file
    CHECK(r.ranges.front().offset > b.manifest.tracks[0].ranges.front().offset);
    bool descending = false;
    for (size_t i = 1; i < r.ranges.size(); ++i) descending = descending || r.ranges[i].offset < r.ranges[i - 1].offset;
    CHECK(descending);
    // one track, one chunk after the other: one range
    const mb::Built single = mb::file_of(movie({tr::aac(aac_lc())}));
    CHECK(exact(single.bytes, read(single.bytes)).ranges.size() == 1);
    // two tracks, track 1's samples directly in front of track 2's: track ID order is file order, one range across both
    tr::Aac second = aac_lc(9);
    second.track_id = 2;
    const mb::Built both = mb::file_of(movie({tr::aac(aac_lc()), tr::aac(second)}));
    const ag4::AudioRanges joined = exact(both.bytes, read(both.bytes));
    REQUIRE(joined.ranges.size() == 1);
    CHECK(joined.ranges[0].length == 29 * 6);
}

TEST_CASE("mp4 reader: overlapping samples are a warning at the analysis and InvalidStructure for the digest", "[mp4]") {
    tr::Aac second = aac_lc();
    second.track_id = 2;
    const mb::Built b = mb::file_of(movie({tr::aac(aac_lc()), tr::aac(second)}));
    Bytes x = b.bytes;
    const size_t stco1 = find_type(x, "stco", 0), stco2 = find_type(x, "stco", 1);
    put32(x, stco2 + 12, get32(x, stco1 + 12));   // the first chunk of track 2 at the first chunk of track 1
    const FileModel m = read(x);
    CHECK(has(m, Severity::Warning, "audio samples overlap"));
    CHECK(exact_status(x, m) == AG4_INVALID_STRUCTURE);
    // ranges_valid in sample order: disjoint in any order is valid, an overlap is not
    ag4::AudioRanges r;
    r.in_sample_order = true;
    r.ranges = {{100, 10}, {50, 10}, {110, 5}};
    CHECK(ag4::ranges_valid(r, 200));
    r.ranges = {{100, 10}, {50, 51}};
    CHECK_FALSE(ag4::ranges_valid(r, 200));
    r.ranges = {{100, 10}, {50, 10}};
    r.in_sample_order = false;
    CHECK_FALSE(ag4::ranges_valid(r, 200));   // the other formats stay ascending
}

TEST_CASE("mp4 reader: the sample ranges are bounded by MaxMp4SampleRanges", "[mp4]") {
    const mb::Built b = mb::file_of(movie({tr::aac(aac_lc())}));
    ag4::ReaderOptions o;
    // the analysis charges the one stts and the one stsc entry and the 20 samples once; so does the exact computation with a budget of its own
    o.limits.max_mp4_sample_ranges = 22;
    const FileModel m = read(b.bytes, o);
    CHECK(exact_status(b.bytes, m, o.limits) == 0);
    o.limits.max_mp4_sample_ranges = 21;
    CHECK(read_status(b.bytes, o) == AG4_WORK_BUDGET_EXCEEDED);
    ag4::Limits small;
    small.max_mp4_sample_ranges = 21;
    CHECK(exact_status(b.bytes, m, small) == AG4_WORK_BUDGET_EXCEEDED);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Point 4: QuickTime pseudo samples
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("mp4 reader: uncompressed QuickTime audio whose stsz gives every sample 1 byte counts frames (pseudo samples)", "[mp4]") {
    for (unsigned version : {0u, 1u}) {
        CAPTURE(version);
        tr::Pcm p;   // 3000 frames of 4 bytes in chunks of 1000
        p.qt_version = version;
        const mb::Built b = mb::file_of(qt_movie({tr::pcm(p)}));
        Bytes x = b.bytes;
        const size_t stsz = find_type(x, "stsz");
        REQUIRE(get32(x, stsz + 8) == 4);
        put32(x, stsz + 8, 1);   // QTFF: "the sample tables pretend 1-byte uncompressed samples"
        const FileModel m = read(x);
        CHECK(m.audio.samples == 3000);
        CHECK(m.audio.samples_exact);
        CHECK(m.audio.bitrate_average == 44100 * 2 * 16);
        CHECK_FALSE(has(m, Severity::Warning, ""));
        CHECK(same(exact(x, m).ranges, promised(b.manifest)));
        if (version != 0) continue;
        // in an ISO file the same table means 1-byte samples: no pseudo samples
        mb::MovieSpec iso = movie({tr::pcm(p)});
        Bytes y = mb::file_of(iso).bytes;
        put32(y, find_type(y, "stsz") + 8, 1);
        const FileModel n = read(y);
        CHECK(exact(y, n).ranges.front().length == 1000);   // the first chunk: 1000 samples of one byte
    }
    {   // Decision 8 (owner, 2026-10-15): a version 1 sound description in an ISO file has the QuickTime layout, and so its pseudo samples
        tr::Pcm p;
        p.qt_version = 1;
        const mb::Built b = mb::file_of(movie({tr::pcm(p)}));
        Bytes x = b.bytes;
        put32(x, find_type(x, "stsz") + 8, 1);
        const FileModel m = read(x);
        CHECK(m.audio.samples == 3000);
        CHECK(m.audio.bitrate_average == 44100 * 2 * 16);
        CHECK(same(exact(x, m).ranges, promised(b.manifest)));
    }
    // version 1 with samples_per_packet that does not divide the chunk: InvalidStructure for the digest, a warning
    tr::Pcm p;
    p.qt_version = 1;
    const mb::Built b = mb::file_of(qt_movie({tr::pcm(p)}));
    Bytes x = b.bytes;
    put32(x, find_type(x, "stsz") + 8, 1);
    const size_t entry = find_type(x, "twos");
    put32(x, entry + 4 + 28, 3);   // samples_per_packet: 1000 frames per chunk are not whole packets of 3
    const FileModel m = read(x);
    CHECK(has(m, Severity::Warning, "not a whole number of packets"));
    CHECK(exact_status(x, m) == AG4_INVALID_STRUCTURE);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Decision 8: fragmented files
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

mb::MovieSpec fragmented(mb::BaseMode base, int mehd, uint32_t movie_timescale = 1000) {
    mb::MovieSpec spec = movie({tr::aac(aac_lc())});
    spec.timescale = movie_timescale;
    spec.fragment_options.mehd_version = mehd;
    for (int f = 0; f < 2; ++f) {
        mb::FragmentSpec fs;
        fs.sequence = static_cast<uint32_t>(f + 1);
        mb::TrafSpec t;
        t.base = base;
        mb::RunSpec r1, r2;
        r1.count = 6;
        r2.count = 4;
        t.runs = {r1, r2};
        fs.trafs = {t};
        spec.fragments.push_back(fs);
    }
    return spec;
}

}  // namespace

TEST_CASE("mp4 reader: fragmented files: the samples of the runs, the duration from their sum or mehd", "[mp4]") {
    for (const mb::BaseMode base : {mb::BaseMode::DefaultBaseIsMoof, mb::BaseMode::Explicit, mb::BaseMode::Implicit}) {
        CAPTURE(static_cast<int>(base));
        const mb::Built b = mb::file_of(fragmented(base, -1));
        const FileModel m = read_and_check(b);
        CHECK(m.format.codec == Codec::Aac);
        CHECK(m.audio.samples == 20 * 1024);
        CHECK(m.audio.samples_exact);
        CHECK(m.audio.bitrate_average == 20 * 6 * 8 * 44100 / (20 * 1024));
        size_t moofs = 0;
        for (const LayoutNode& n : m.layout.children) {
            if (n.name != "moof") continue;
            ++moofs;
            CHECK(n.state == Understanding::Understood);
        }
        CHECK(moofs == 2);
        CHECK(m.audio_ranges.ranges.size() == 2);   // the two mdat payloads
    }
    // mehd in the movie timescale (Decision 4 of 2026-10-15: only compared): the samples are the runs' in any timescale
    const FileModel e = read_and_check(mb::file_of(fragmented(mb::BaseMode::DefaultBaseIsMoof, 1, 44100)));
    CHECK(e.audio.samples == 20 * 1024);
    CHECK(e.audio.samples_exact);
    // in milliseconds: 464 ms (464.4 rounded by the builder) agree with the 20480 samples; before 2026-10-15 they were 20462 samples, not exact
    const FileModel ms = read_and_check(mb::file_of(fragmented(mb::BaseMode::DefaultBaseIsMoof, 0)));
    CHECK(ms.audio.samples == 20 * 1024);
    CHECK(ms.audio.samples_exact);
    CHECK_FALSE(has(ms, Severity::Warning, "mehd"));
}

TEST_CASE("mp4 reader: a moof in a file whose moov has no mvex is a damaged leaf, its samples are not used", "[mp4]") {
    mb::MovieSpec spec = fragmented(mb::BaseMode::DefaultBaseIsMoof, -1);
    spec.fragment_options.mvex = false;
    const mb::Built b = mb::file_of(spec);
    const FileModel m = read(b.bytes);
    CHECK(has(m, Severity::Warning, "no 'mvex'"));
    for (const LayoutNode& n : m.layout.children)
        if (n.name == "moof") {
            CHECK(n.state == Understanding::Damaged);
            CHECK(n.children.empty());
        }
    CHECK(m.audio.samples == 0);
    CHECK(exact(b.bytes, m).ranges.empty());
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Decisions 9 to 12 and 11: tags, items, pictures, fields
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("mp4 reader: the iTunes items and their fields (Decision 11)", "[mp4]") {
    const Bytes jpeg = mb::bytes_of({0xFF, 0xD8, 0xFF, 0xE0, 1, 2, 3, 4});
    const Bytes png = mb::bytes_of({0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 9, 9});
    mb::MovieSpec spec = movie({tr::aac(aac_lc())});
    spec.moov_extra = mb::udta({mb::itunes_meta({
        mb::text_item_multi(mb::cc("nam"), {"Title", "Second title"}),
        mb::text_item(mb::cc("ART"), "Artist"),
        mb::text_item("aART", "Album artist"),
        mb::text_item(mb::cc("alb"), "Album"),
        mb::text_item(mb::cc("com"), "Composer (c)com"),
        mb::text_item(mb::cc("wrt"), "Writer"),
        mb::gnre(18),   // ID3v1 17 + 1: Rock
        mb::trkn(3, 12),
        mb::disk(1, 2),
        mb::text_item(mb::cc("day"), "2007-05-01"),
        mb::text_item(mb::cc("cmt"), "Comment"),
        mb::text_item(mb::cc("lyr"), "Lyrics"),
        mb::text_item("cprt", "Copyright"),
        mb::text_item(mb::cc("enc"), "Encoded by"),
        mb::text_item(mb::cc("too"), "Encoder"),
        mb::int_item("tmpo", 120, 2),
        mb::int_item("cpil", 1, 1),
        mb::freeform_text("com.apple.iTunes", "ISRC", "USRC17607839"),
        mb::freeform_text("com.apple.iTunes", "replaygain_track_gain", "-6.5 dB"),
        mb::freeform_text("com.apple.iTunes", "replaygain_album_gain", "-7.0 dB"),
        mb::int_item("rtng", 1, 1),
        mb::covr({mb::Image{13, jpeg}, mb::Image{14, png}}),
    })});
    const mb::Built b = mb::file_of(spec);
    const FileModel m = read_and_check(b);
    REQUIRE(count_tags(m, TagType::Mp4Ilst) == 1);
    const ag4::TagInstance* t = tag_of(m, TagType::Mp4Ilst);
    REQUIRE(t != nullptr);
    CHECK(t->position == ag4::TagPosition::Inside);
    const size_t ilst = find_type(b.bytes, "ilst") - 4;
    CHECK(t->range.offset == ilst);
    CHECK(t->range.length == get32(b.bytes, ilst));
    CHECK(ag4::field_values(m, Field::Title) == std::vector<std::string>{"Title", "Second title"});
    CHECK(field(m, Field::Artist) == "Artist");
    CHECK(field(m, Field::AlbumArtist) == "Album artist");
    CHECK(field(m, Field::Album) == "Album");
    CHECK(field(m, Field::Composer) == "Writer");   // (c)wrt before (c)com
    CHECK(field(m, Field::Genre) == "Rock");
    CHECK(field(m, Field::Track) == "3");
    CHECK(field(m, Field::TrackTotal) == "12");
    CHECK(field(m, Field::Disc) == "1");
    CHECK(field(m, Field::DiscTotal) == "2");
    CHECK(field(m, Field::Date) == "2007-05-01");
    CHECK(field(m, Field::Year) == "2007");
    CHECK(field(m, Field::Comment) == "Comment");
    CHECK(field(m, Field::Lyrics) == "Lyrics");
    CHECK(field(m, Field::Copyright) == "Copyright");
    CHECK(field(m, Field::Encoder) == "Encoder");   // (c)too before (c)enc
    CHECK(field(m, Field::Bpm) == "120");
    CHECK(field(m, Field::Compilation) == "1");
    CHECK(field(m, Field::Isrc) == "USRC17607839");
    CHECK(field(m, Field::ReplayGainTrack) == "-6.5 dB");
    CHECK(field(m, Field::ReplayGainAlbum) == "-7.0 dB");
    CHECK(field(m, Field::Rating).empty());   // rtng is the content advisory
    // the pictures: front covers, the data in the file
    REQUIRE(m.pictures.size() == 2);
    CHECK(m.pictures[0].type == ag4::PictureType::FrontCover);
    CHECK(m.pictures[0].mime == "image/jpeg");
    CHECK(m.pictures[1].mime == "image/png");
    CHECK(m.pictures[1].size == png.size());
    // (c)gen wins over gnre; an empty total is no total; gnre out of the list gives no genre
    mb::MovieSpec g = movie({tr::aac(aac_lc())});
    g.moov_extra = mb::udta({mb::itunes_meta({mb::gnre(200), mb::trkn(5, 0), mb::text_item(mb::cc("gen"), "Free text")})});
    const FileModel gm = read_and_check(mb::file_of(g));
    CHECK(field(gm, Field::Genre) == "Free text");
    CHECK(field(gm, Field::Track) == "5");
    CHECK(field(gm, Field::TrackTotal).empty());
    g.moov_extra = mb::udta({mb::itunes_meta({mb::gnre(200)})});
    CHECK(field(read_and_check(mb::file_of(g)), Field::Genre).empty());
}

namespace {

// A file with a Title in every kind of MP4 metadata that `kinds` names: "ilst", "mdta", "udta", "3gpp", "id32".
mb::MovieSpec all_kinds(const std::vector<std::string>& kinds) {
    const auto with = [&](const char* k) { return std::find(kinds.begin(), kinds.end(), k) != kinds.end(); };
    mb::MovieSpec spec = movie({tr::aac(aac_lc())});
    std::vector<mb::Part> udta;
    if (with("udta")) udta.push_back(mb::qt_text_item(mb::cc("nam"), {mb::qt_string_iso("eng", "T-udta")}));
    if (with("3gpp")) udta.push_back(mb::asset_text("titl", "eng", "T-3gpp"));
    if (with("ilst")) udta.push_back(mb::itunes_meta({mb::text_item(mb::cc("nam"), "T-ilst")}));
    if (with("id32")) udta.push_back(mb::id32_meta({mb::id32_box("eng", mb::id3v2_text_tag({{"TIT2", "T-id32"}}), {})}));
    std::vector<mb::Part> parts;
    if (!udta.empty()) parts.push_back(mb::udta(udta));
    if (with("mdta")) parts.push_back(mb::mdta_meta({mb::MdtaKey{"mdta", "com.apple.quicktime.title"}}, {mb::mdta_text(1, "com.apple.quicktime.title", "T-mdta")}));
    spec.moov_extra = mb::join(parts);
    return spec;
}

}  // namespace

TEST_CASE("mp4 reader: the field priority ilst -> mdta -> udta -> 3GPP -> ID32 (Decision 11)", "[mp4]") {
    std::vector<std::string> kinds = {"id32", "3gpp", "udta", "mdta", "ilst"};
    const std::vector<std::string> expected = {"T-ilst", "T-mdta", "T-udta", "T-3gpp", "T-id32"};
    for (size_t i = 0; i < expected.size(); ++i) {
        CAPTURE(kinds.size());
        const FileModel m = read_and_check(mb::file_of(all_kinds(kinds)));
        CHECK(count_tags(m, TagType::Mp4Ilst) == (i < 1 ? 1u : 0u));
        CHECK(count_tags(m, TagType::Mp4Mdta) == (i < 2 ? 1u : 0u));
        CHECK(count_tags(m, TagType::Mp4Udta) == (i < 3 ? 1u : 0u));
        CHECK(count_tags(m, TagType::Asset3gpp) == (i < 4 ? 1u : 0u));
        CHECK(count_tags(m, TagType::Id3v2InContainer) == 1u);
        CHECK(field(m, Field::Title) == expected[i]);
        kinds.pop_back();
    }
}

// O3 of the plan of step 8b (owner, 2026-12-25): what FFmpeg writes into a .mov, and into any MP4 file with -movflags use_metadata_tags.
TEST_CASE("mp4 reader: Album and Genre of the QuickTime user data, the bare names of FFmpeg in mdta", "[mp4]") {
    mb::MovieSpec spec = movie({tr::aac(aac_lc())});
    spec.moov_extra = mb::udta({mb::qt_text_item(mb::cc("alb"), {mb::qt_string_iso("und", "U-album")}), mb::qt_text_item(mb::cc("gen"), {mb::qt_string_iso("und", "U-genre")})});
    const FileModel u = read_and_check(mb::file_of(spec));
    CHECK(field(u, Field::Album) == "U-album");
    CHECK(field(u, Field::Genre) == "U-genre");

    const std::vector<std::pair<const char*, const char*>> bare = {{"title", "t"}, {"artist", "a"}, {"album", "l"}, {"album_artist", "aa"}, {"composer", "c"}, {"genre", "g"},
                                                                   {"date", "2020-05-06"}, {"track", "3/9"}, {"disc", "1/2"}, {"comment", "k"}, {"copyright", "r"}, {"encoder", "e"}};
    std::vector<mb::MdtaKey> keys;
    std::vector<mb::Part> items;
    for (const auto& [key, value] : bare) {
        keys.push_back({"mdta", key});
        items.push_back(mb::mdta_text(static_cast<uint32_t>(keys.size()), key, value));
    }
    spec.moov_extra = mb::mdta_meta(keys, items);
    const FileModel m = read_and_check(mb::file_of(spec));
    const std::vector<std::pair<Field, const char*>> expected = {{Field::Title, "t"}, {Field::Artist, "a"}, {Field::Album, "l"}, {Field::AlbumArtist, "aa"}, {Field::Composer, "c"},
                                                                 {Field::Genre, "g"}, {Field::Date, "2020-05-06"}, {Field::Year, "2020"}, {Field::Track, "3"}, {Field::TrackTotal, "9"},
                                                                 {Field::Disc, "1"}, {Field::DiscTotal, "2"}, {Field::Comment, "k"}, {Field::Copyright, "r"}, {Field::Encoder, "e"}};
    for (const auto& [f, value] : expected) {
        INFO("field " << static_cast<int>(f));
        CHECK(field(m, f) == value);
    }

    // the name of Apple's list comes first, wherever it stands
    spec.moov_extra = mb::mdta_meta({{"mdta", "title"}, {"mdta", "com.apple.quicktime.title"}}, {mb::mdta_text(1, "title", "bare"), mb::mdta_text(2, "com.apple.quicktime.title", "apple")});
    CHECK(field(read_and_check(mb::file_of(spec)), Field::Title) == "apple");
}

TEST_CASE("mp4 reader: the mapping of mdta, QuickTime user data and 3GPP (Decision 11)", "[mp4]") {
    mb::MovieSpec spec = movie({tr::aac(aac_lc())});
    const std::vector<mb::MdtaKey> keys = {{"mdta", "com.apple.quicktime.artist"}, {"mdta", "com.apple.quicktime.album.artist"},
                                           {"mdta", "com.apple.quicktime.creationdate"}, {"mdta", "com.apple.quicktime.software"}};
    spec.moov_extra = mb::mdta_meta(keys, {mb::mdta_text(1, keys[0].value, "M-artist"), mb::mdta_text(2, keys[1].value, "M-album-artist"),
                                           mb::mdta_text(3, keys[2].value, "2011-02-03T04:05:06Z"), mb::mdta_text(4, keys[3].value, "M-software")});
    FileModel m = read_and_check(mb::file_of(spec));
    CHECK(field(m, Field::Artist) == "M-artist");
    CHECK(field(m, Field::AlbumArtist) == "M-album-artist");
    CHECK(field(m, Field::Date) == "2011-02-03T04:05:06Z");
    CHECK(field(m, Field::Year) == "2011");
    CHECK(field(m, Field::Encoder) == "M-software");

    spec.moov_extra = mb::udta({mb::qt_text_item(mb::cc("prf"), {mb::qt_string_iso("eng", "Performer")}),
                                mb::qt_text_item(mb::cc("inf"), {mb::qt_string_iso("eng", "Information")}),
                                mb::qt_text_item(mb::cc("com"), {mb::qt_string_iso("eng", "U-composer")}),
                                mb::qt_text_item(mb::cc("cpy"), {mb::qt_string_iso("eng", "U-copyright")}),
                                mb::qt_text_item(mb::cc("swr"), {mb::qt_string_iso("eng", "U-software")}),
                                mb::qt_text_item(mb::cc("isr"), {mb::qt_string_iso("eng", "U-isrc")}),
                                mb::qt_text_item(mb::cc("day"), {mb::qt_string_iso("eng", "1999")}),
                                mb::qt_text_item(mb::cc("nam"), {mb::qt_string_iso("eng", "English"), mb::qt_string_iso("deu", "Deutsch")})});
    m = read_and_check(mb::file_of(spec));
    CHECK(field(m, Field::Artist) == "Performer");   // (c)ART else (c)prf
    CHECK(field(m, Field::Comment) == "Information");   // (c)cmt else (c)inf
    CHECK(field(m, Field::Composer) == "U-composer");
    CHECK(field(m, Field::Copyright) == "U-copyright");
    CHECK(field(m, Field::Encoder) == "U-software");
    CHECK(field(m, Field::Isrc) == "U-isrc");
    CHECK(field(m, Field::Year) == "1999");
    CHECK(ag4::field_values(m, Field::Title) == std::vector<std::string>{"English", "Deutsch"});   // the translations: a list

    spec.moov_extra = mb::udta({mb::asset_text("perf", "eng", "3-performer"), mb::asset_albm("eng", "3-album", 7u), mb::asset_yrrc(2004),
                                mb::asset_text("gnre", "eng", "3-genre"), mb::asset_text("dscp", "eng", "3-description"),
                                mb::asset_text("cprt", "eng", "3-copyright")});
    m = read_and_check(mb::file_of(spec));
    CHECK(field(m, Field::Artist) == "3-performer");
    CHECK(ag4::field_values(m, Field::Album) == std::vector<std::string>{"3-album"});   // not the track number
    CHECK(field(m, Field::Year) == "2004");
    CHECK(field(m, Field::Genre) == "3-genre");
    CHECK(field(m, Field::Comment) == "3-description");
    CHECK(field(m, Field::Copyright) == "3-copyright");
}

TEST_CASE("mp4 reader: one tag per location and kind; the user data split into runs; the movie's tags before the tracks'", "[mp4]") {
    // udta: (c)nam, titl, (c)ART, chpl, meta: two QuickTime text runs, one 3GPP run, the chapters, the iTunes items
    mb::MovieSpec spec = movie({tr::aac(aac_lc())});
    spec.moov_extra = mb::udta({mb::qt_text_item(mb::cc("nam"), {mb::qt_string_iso("eng", "Movie title")}), mb::asset_text("titl", "eng", "3gpp title"),
                                mb::qt_text_item(mb::cc("ART"), {mb::qt_string_iso("eng", "Artist")}), mb::chpl(1, {{0, "One"}, {100, "Two"}}),
                                mb::itunes_meta({mb::text_item(mb::cc("alb"), "Album")})});
    spec.tracks[0].extra = mb::udta({mb::qt_text_item(mb::cc("nam"), {mb::qt_string_iso("eng", "Track title")})});
    const mb::Built b = mb::file_of(spec);
    const FileModel m = read_and_check(b);
    CHECK(count_tags(m, TagType::Mp4Udta) == 3);
    CHECK(count_tags(m, TagType::Asset3gpp) == 1);
    CHECK(count_tags(m, TagType::Mp4Chapters) == 1);
    CHECK(count_tags(m, TagType::Mp4Ilst) == 1);
    CHECK(has(m, Severity::Info, "2 tags, one per run"));
    // the movie's title, not the track's (the track's udta lies in front of the movie's in the file)
    CHECK(field(m, Field::Title) == "Movie title");
    CHECK(field(m, Field::Artist) == "Artist");
    CHECK(field(m, Field::Album) == "Album");
    const ag4::TagInstance* last_udta = tag_of(m, TagType::Mp4Udta, 2);
    REQUIRE(last_udta != nullptr);
    REQUIRE(!last_udta->items.empty());
    CHECK(last_udta->items[0].texts.front() == "Track title");
    for (const ag4::TagInstance& t : m.tags) CHECK(t.position == ag4::TagPosition::Inside);
}

TEST_CASE("mp4 reader: ID32 at the file level and mdta pictures", "[mp4]") {
    const Bytes png = mb::bytes_of({0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 5});
    mb::MovieSpec spec = movie({tr::aac(aac_lc())});
    spec.file_extra = mb::id32_meta({mb::id32_box("eng", mb::id3v2_text_tag({{"TIT2", "File level"}}), {}),
                                     mb::id32_box("deu", mb::id3v2_text_tag({{"TPE1", "Zweiter"}}), {})});
    spec.moov_extra = mb::mdta_meta({mb::MdtaKey{"mdta", "com.apple.quicktime.artwork"}}, {mb::mdta_artwork(1, mb::Image{14, png})});
    const FileModel m = read_and_check(mb::file_of(spec));
    CHECK(count_tags(m, TagType::Id3v2InContainer) == 2);
    CHECK(field(m, Field::Title) == "File level");
    CHECK(field(m, Field::Artist) == "Zweiter");
    REQUIRE(m.pictures.size() == 1);
    CHECK(m.pictures[0].type == ag4::PictureType::FrontCover);
    CHECK(m.pictures[0].size == png.size());
}

TEST_CASE("mp4 reader: more tags than MaxTagsPerFile is LimitExceeded", "[mp4]") {
    const mb::Built b = mb::file_of(all_kinds({"ilst", "mdta", "udta", "3gpp", "id32"}));
    ag4::ReaderOptions o;
    o.limits.max_tags_per_file = 5;
    CHECK(read_status(b.bytes, o) == 0);
    o.limits.max_tags_per_file = 4;
    CHECK(read_status(b.bytes, o) == AG4_LIMIT_EXCEEDED);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Decision 13 and point 5: chapters
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("mp4 reader: the chapter track and chpl, start and end in ms", "[mp4]") {
    mb::TrackSpec audio = tr::aac(aac_lc());
    audio.tref = {{"chap", {2}}};
    const mb::TrackSpec text = mb::chapter_track(2, {{0, "Intro"}, {150, "Middle"}, {300, "End"}}, 464);
    mb::MovieSpec spec = movie({audio, text});
    spec.moov_extra = mb::udta({mb::chpl(1, {{0, "Nero one"}, {200, "Nero two"}})});
    const mb::Built b = mb::file_of(spec);
    const FileModel m = read_and_check(b);
    REQUIRE(count_tags(m, TagType::Mp4Chapters) == 2);
    const ag4::TagInstance* nero = tag_of(m, TagType::Mp4Chapters, 0);
    const ag4::TagInstance* track = tag_of(m, TagType::Mp4Chapters, 1);   // the chapter track comes last
    REQUIRE(nero->items.size() == 2);
    CHECK(nero->items[0].key == "chpl");
    CHECK(nero->items[1].numbers == std::vector<uint64_t>{200, 464});   // the end of the last: the movie duration (464 ms)
    REQUIRE(track->items.size() == 3);
    CHECK(track->items[0].key == "chap");
    CHECK(track->items[0].texts == std::vector<std::string>{"Intro"});
    CHECK(track->items[0].numbers == std::vector<uint64_t>{0, 150});
    CHECK(track->items[1].numbers == std::vector<uint64_t>{150, 300});
    CHECK(track->items[2].numbers == std::vector<uint64_t>{300, 464});
    // point 5: the range of the chapter track's tag is the hull of its samples, inside the mdat, and holds no other tag
    const mb::ManifestTrack& tt = b.manifest.tracks[1];
    REQUIRE(tt.ranges.size() == 1);
    CHECK(track->range.offset == tt.ranges[0].offset);
    CHECK(track->range.length == tt.ranges[0].size);
    // the text track is no audio: the digest is the audio track's
    CHECK(same(exact(b.bytes, m).ranges, promised(b.manifest)));
}

TEST_CASE("mp4 reader: a chapter track outside one mdat, of another handler or missing is not read", "[mp4]") {
    mb::TrackSpec audio = tr::aac(aac_lc());
    audio.tref = {{"chap", {2}}};
    const mb::TrackSpec text = mb::chapter_track(2, {{0, "A"}, {100, "B"}}, 464);
    const mb::Built b = mb::file_of(movie({audio, text}));
    // the samples of the text track pointed into the moov
    Bytes x = b.bytes;
    put32(x, find_type(x, "stco", 1) + 12, static_cast<uint32_t>(find_type(x, "moov") + 4));
    const FileModel m = read(x);
    CHECK(count_tags(m, TagType::Mp4Chapters) == 0);
    CHECK(has(m, Severity::Warning, "do not lie in one 'mdat'"));
    // a chapter reference to a track that does not exist
    mb::TrackSpec lost = audio;
    lost.tref = {{"chap", {9}}};
    const FileModel n = read_and_check(mb::file_of(movie({lost, text})));
    CHECK(count_tags(n, TagType::Mp4Chapters) == 0);
    CHECK(has(n, Severity::Warning, "does not exist"));
    // a disabled track's reference does not count (QTFF: an enabled track)
    mb::TrackSpec disabled = audio;
    disabled.tkhd_flags = 2;
    CHECK(count_tags(read_and_check(mb::file_of(movie({disabled, text}))), TagType::Mp4Chapters) == 0);
    // a chapter reference to a video track: no chapters, an info
    mb::TrackSpec video = text;
    video.handler = "vide";
    const FileModel v = read_and_check(mb::file_of(movie({audio, video})));
    CHECK(count_tags(v, TagType::Mp4Chapters) == 0);
    CHECK(has(v, Severity::Info, "not 'text'"));
    // more chapters than MaxChapterNodes
    ag4::ReaderOptions o;
    o.limits.max_chapter_nodes = 1;
    CHECK(read_status(b.bytes, o) == AG4_LIMIT_EXCEEDED);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Decision 14: what is not read
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("mp4 reader: a compressed or reference movie is Unsupported", "[mp4]") {
    for (const char* type : {"cmov", "rmra"}) {
        CAPTURE(type);
        mb::MovieSpec spec = movie({tr::aac(aac_lc())});
        spec.moov_extra = mb::raw(mb::box(type, mb::zeros(16)));
        CHECK(read_status(mb::file_of(spec).bytes) == AG4_UNSUPPORTED);
    }
}

TEST_CASE("mp4 reader: an audio track whose data are in another file is read without a digest", "[mp4]") {
    mb::TrackSpec t = tr::aac(aac_lc());
    t.data_self = false;
    mb::MovieSpec spec = movie({t});
    spec.moov_extra = mb::udta({mb::itunes_meta({mb::text_item(mb::cc("nam"), "Elsewhere")})});
    const mb::Built b = mb::file_of(spec);
    const FileModel m = read(b.bytes);
    CHECK(m.format.codec == Codec::Aac);
    CHECK(m.audio.samples == 20 * 1024);
    CHECK(field(m, Field::Title) == "Elsewhere");
    CHECK(has(m, Severity::Warning, "in another file"));
    CHECK(exact_status(b.bytes, m) == AG4_UNSUPPORTED);
    // a second audio track in the file does not change that
    tr::Aac local = aac_lc();
    local.track_id = 2;
    const mb::Built two = mb::file_of(movie({t, tr::aac(local)}));
    CHECK(exact_status(two.bytes, read(two.bytes)) == AG4_UNSUPPORTED);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// MaxMemoryPerHandle (concept 7.1): the estimate of what the reader keeps
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

// ftyp and a moov of `count` empty `trak` boxes: 8 bytes each in the file, a box of the walk, a track of the movie and a layout node in memory.
Bytes empty_traks(size_t count) {
    const Bytes trak = mb::box("trak");
    Bytes traks;
    traks.reserve(count * trak.size());
    for (size_t i = 0; i < count; ++i) mb::append(traks, trak);
    return mb::cat({mb::ftyp("M4A ", 0, {"M4A ", "isom"}), mb::box("moov", traks)});
}

}  // namespace

TEST_CASE("mp4 reader: 600,000 empty trak boxes exceed MaxMemoryPerHandle (the fuzz finding of M2.6c)", "[mp4]") {
    // 4.8 MB of file; without the memory budget the reader kept about 530 bytes per trak (about 300 MB) and returned a model.  The limit is set to
    // the 32-bit default explicitly, so that the test is the same in both builds.
    const Bytes f = empty_traks(600000);
    CHECK(f.size() < 5000000);
    ag4::ReaderOptions o;
    o.limits.max_memory_per_handle = 128 * ag4::Limits::kMiB;
    CHECK(o.limits.max_scan_bytes_per_analysis >= 600001 * 8);   // the scan budget alone lets the walk through
    CHECK(read_status(f, o) == AG4_LIMIT_EXCEEDED);
}

TEST_CASE("mp4 reader: a normal file stays well below MaxMemoryPerHandle", "[mp4]") {
    // 1 MiB, the smallest value the option takes and 1/512 of the 64-bit default, is enough for the analysis and the exact ranges of a file with
    // every kind of tag and of a fragmented file
    ag4::ReaderOptions o;
    o.limits.max_memory_per_handle = 1 * ag4::Limits::kMiB;
    for (const mb::Built& b : {mb::file_of(all_kinds({"ilst", "mdta", "udta", "3gpp", "id32"})), mb::file_of(fragmented(mb::BaseMode::DefaultBaseIsMoof, 1))}) {
        const FileModel m = read(b.bytes, o);
        CHECK(m.format.codec == Codec::Aac);
        CHECK(exact_status(b.bytes, m, o.limits) == 0);
    }
    // 2,000 empty trak boxes (16 KB) are charged more than 128 bytes and less than 4 KiB each (about 2,100 in a 64-bit debug build: the box of
    // the walk, the track with its two issues, the layout node)
    const Bytes f = empty_traks(2000);
    o.limits.max_memory_per_handle = 2000 * 128;
    CHECK(read_status(f, o) == AG4_LIMIT_EXCEEDED);
    o.limits.max_memory_per_handle = 2000 * 4096;
    CHECK(read_status(f, o) == 0);
}

TEST_CASE("mp4 reader: a udta of text items alternating with other boxes is read in linear time", "[mp4]") {
    // MaxTagsPerFile 1024 (its largest value) allows 1024 runs.  The runs come first, followed by a long tail of other boxes: the old code copied
    // the whole child list of the udta for every run (1024 x 300,000 boxes, minutes in a debug build); now a run is a view of the children.
    constexpr size_t kRuns = 1024;
    constexpr size_t kTail = 300000;
    std::vector<mb::Part> parts;
    for (size_t k = 0; k < kRuns; ++k) {
        parts.push_back(mb::qt_text_item(mb::cc("nam"), {mb::qt_string_iso("eng", "T" + std::to_string(k))}));
        parts.push_back(mb::raw(mb::box("free")));
    }
    Bytes tail;
    tail.reserve(kTail * 8);
    for (size_t k = 0; k < kTail; ++k) mb::append(tail, mb::box("free"));
    parts.push_back(mb::raw(tail));
    mb::MovieSpec spec = movie({tr::aac(aac_lc())});
    spec.moov_extra = mb::udta(parts);
    const mb::Built b = mb::file_of(spec);
    ag4::ReaderOptions o;
    o.limits.max_tags_per_file = 1024;
    const auto t0 = std::chrono::steady_clock::now();
    const FileModel m = read(b.bytes, o);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    CHECK(count_tags(m, TagType::Mp4Udta) == kRuns);
    CHECK(has(m, Severity::Info, "1024 tags, one per run"));
    const ag4::TagInstance* last = tag_of(m, TagType::Mp4Udta, kRuns - 1);
    REQUIRE(last != nullptr);
    REQUIRE(last->items.size() == 1);
    CHECK(last->items[0].texts.front() == "T1023");
    CHECK(seconds < 30.0);   // the linear reader takes a fraction of a second
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Task 10: the deviations of real files, decided by the owner on 2026-10-15 (docs/formats/mp4.md)
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

// ID3v1 with a title; Lyrics3 v2 with one field; APEv2 with header, footer and one item Title (the shapes of test_flac_reader.cpp).
Bytes id3v1_tag(std::string_view title) {
    Bytes b(128, std::byte{0});
    std::memcpy(b.data(), "TAG", 3);
    std::memcpy(b.data() + 3, title.data(), title.size());
    b[127] = std::byte{255};
    return b;
}
Bytes lyrics3v2_tag() {
    const std::string body = "LYRICSBEGININD0000200";
    return mb::text(body + "0000" + std::to_string(body.size()) + "LYRICS200");
}
Bytes ape_tag(std::string_view title) {
    Bytes item;
    const uint32_t n = static_cast<uint32_t>(title.size());
    for (int i = 0; i < 4; ++i) item.push_back(static_cast<std::byte>((n >> (8 * i)) & 0xFF));
    for (int i = 0; i < 4; ++i) item.push_back(std::byte{0});
    mb::append(item, mb::text("Title"));
    item.push_back(std::byte{0});
    mb::append(item, mb::text(title));
    auto block = [&](bool header) {
        Bytes b = mb::text("APETAGEX");
        const uint32_t fields[4] = {2000, static_cast<uint32_t>(item.size() + 32), 1, 0x80000000u | (header ? 0x20000000u : 0u)};
        for (uint32_t v : fields)
            for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
        b.resize(32, std::byte{0});
        return b;
    };
    return mb::cat({block(true), item, block(false)});
}
// An ID3v2.3 tag with TIT2 = `title` (ISO 8859-1) and 10 bytes of padding.
Bytes id3v2_tag(std::string_view title) {
    Bytes body = mb::text("TIT2");
    mb::append(body, mb::u32(title.size() + 1));
    mb::append(body, mb::zeros(3));   // flags, encoding ISO 8859-1
    mb::append(body, mb::text(title));
    body.resize(body.size() + 10, std::byte{0});
    const uint32_t n = static_cast<uint32_t>(body.size());
    Bytes h = mb::text("ID3");
    mb::append(h, mb::bytes_of({3, 0, 0, int((n >> 21) & 0x7F), int((n >> 14) & 0x7F), int((n >> 7) & 0x7F), int(n & 0x7F)}));
    return mb::cat({h, body});
}

// Every chunk offset of every stco moved by `delta` (a file behind a leading tag whose offsets were fixed, as corpus bytewise_id3v2_front_offsets_fixed).
void shift_chunk_offsets(Bytes& f, uint32_t delta) {
    for (size_t i = 4; i + 4 <= f.size(); ++i) {
        if (std::memcmp(f.data() + i, "stco", 4) != 0) continue;
        const uint32_t count = get32(f, i + 8);
        for (uint32_t c = 0; c < count; ++c) put32(f, i + 12 + 4 * c, get32(f, i + 12 + 4 * c) + delta);
    }
}

std::vector<ByteRange> shifted(std::vector<ByteRange> r, uint64_t delta) {
    for (ByteRange& x : r) x.offset += delta;
    return r;
}

std::vector<std::string> names(const LayoutNode& root) {
    std::vector<std::string> v;
    for (const LayoutNode& c : root.children) v.push_back(c.name);
    return v;
}

size_t count_diag(const FileModel& m, Severity s, std::string_view text) {
    size_t n = 0;
    for (const ag4::Diagnostic& d : m.diagnostics.entries()) n += d.severity == s && d.text.find(text) != std::string::npos ? 1 : 0;
    return n;
}

}  // namespace

// Decision 5: corpus bytewise_id3v2_front_offsets_fixed (-107 before), bytewise_id3v1_behind / _ape_behind / _lyrics3_behind (the tag bytes read as a box).
TEST_CASE("mp4 reader: an ID3v2 tag in front of ftyp and an ID3v1 tag behind the last box are read as for WAV and FLAC (Decision 5)", "[mp4]") {
    mb::MovieSpec spec = movie({tr::aac(aac_lc())});
    spec.moov_extra = mb::udta({mb::itunes_meta({mb::text_item(mb::cc("ART"), "Ilst Artist")})});
    const mb::Built b = mb::file_of(spec);
    const Bytes front = id3v2_tag("Front Title");
    Bytes mp4 = b.bytes;
    shift_chunk_offsets(mp4, static_cast<uint32_t>(front.size()));
    const Bytes f = mb::cat({front, mp4, id3v1_tag("Behind")});
    const FileModel m = read(f);
    CHECK(m.format.container == Container::Mp4);
    CHECK(m.format.codec == Codec::Aac);
    CHECK(m.format.version == cc4("M4A "));
    CHECK(m.audio.samples == 20 * 1024);
    CHECK(m.audio.samples_exact);
    CHECK(names(m.layout) == std::vector<std::string>{"id3v2", "ftyp", "moov", "mdat", "id3v1"});
    REQUIRE(m.tags.size() == 3);
    CHECK(m.tags[0].type == TagType::Mp4Ilst);   // the tags of the movie first: they come first in the fields
    CHECK(m.tags[1].type == TagType::Id3v2_3);
    CHECK(m.tags[1].position == ag4::TagPosition::Start);
    CHECK(m.tags[1].range.offset == 0);
    CHECK(m.tags[2].type == TagType::Id3v1);
    CHECK(m.tags[2].position == ag4::TagPosition::End);
    CHECK(m.tags[2].range.offset == front.size() + mp4.size());
    CHECK(field(m, Field::Title) == "Front Title");   // no title in the ilst: ID3v2, then ID3v1
    CHECK(field(m, Field::Artist) == "Ilst Artist");
    CHECK(count_diag(m, Severity::Info, "the MP4 family has no place for a tag") == 2);
    CHECK(count_diag(m, Severity::Warning, "") == 0);
    CHECK(m.audio_ranges.limit == front.size() + mp4.size());
    CHECK(same(exact(f, m).ranges, shifted(promised(b.manifest), front.size())));
    // the probe agrees
    const ag4::MemorySource src(f);
    CHECK(ag4::probe(src, "", ag4::Limits{}).container == Container::Mp4);
}

TEST_CASE("mp4 reader: APE, Lyrics3 v2 and ID3v1 behind bytes that are no box: the bytes are an opaque leaf (Decision 5)", "[mp4]") {
    const mb::Built b = mb::file_of(movie({tr::aac(aac_lc())}));
    const Bytes junk(77, std::byte{0x55});
    const Bytes f = mb::cat({b.bytes, junk, ape_tag("From APE"), lyrics3v2_tag(), id3v1_tag("From ID3v1")});
    const FileModel m = read(f);
    CHECK(names(m.layout) == std::vector<std::string>{"ftyp", "moov", "mdat", "data behind the boxes", "ape", "lyrics3v2", "id3v1"});
    const LayoutNode* junk_node = node(m.layout, "data behind the boxes");
    REQUIRE(junk_node != nullptr);
    CHECK(junk_node->state == Understanding::Opaque);
    CHECK(junk_node->range.offset == b.bytes.size());
    CHECK(junk_node->range.length == 77);
    REQUIRE(m.tags.size() == 3);
    CHECK(m.tags[0].type == TagType::Ape2);
    CHECK(m.tags[1].type == TagType::Lyrics3v2);
    CHECK(m.tags[2].type == TagType::Id3v1);
    CHECK(field(m, Field::Title) == "From APE");
    CHECK(has(m, Severity::Info, "77 bytes behind the last box"));
    CHECK(count_diag(m, Severity::Info, "the MP4 family has no place for a tag behind the last box") == 3);
    CHECK(count_diag(m, Severity::Warning, "") == 0);
    CHECK(m.audio_ranges.limit == b.bytes.size());
    CHECK(same(exact(f, m).ranges, promised(b.manifest)));
    // a box past the end of the file with no tag behind it stays a damaged box, as before
    const Bytes cut = mb::cat({b.bytes, junk});
    const FileModel c = read(cut);
    CHECK(c.layout.children.back().state == Understanding::Damaged);
    CHECK(has(c, Severity::Warning, "left in the file"));
    CHECK(c.tags.empty());
}

// Decisions 4 and 4a: corpus bytewise_frag_mehd_half / _double / _zero (samples followed mehd: 264600 / 1058400 / 0; the runs sum to 530224).
TEST_CASE("mp4 reader: fragmented files: mehd is only compared, the samples are the timeline of the runs (Decisions 4, 4a)", "[mp4]") {
    for (const uint32_t factor : {0u, 1u, 2u, 4u}) {   // mehd 0, as written (464 ms), double, four times
        CAPTURE(factor);
        const mb::Built b = mb::file_of(fragmented(mb::BaseMode::DefaultBaseIsMoof, 0));
        Bytes f = b.bytes;
        const size_t mehd = find_type(f, "mehd");
        REQUIRE(get32(f, mehd + 8) == 464);
        put32(f, mehd + 8, 464 * factor);
        const FileModel m = read(f);
        CHECK(m.audio.samples == 20 * 1024);
        CHECK(m.audio.samples_exact);
        CHECK(m.audio.bitrate_average == 20 * 6 * 8 * 44100 / (20 * 1024));
        CHECK(has(m, Severity::Warning, "'mehd' gives the duration") == (factor != 1));
    }
}

TEST_CASE("mp4 reader: fragmented files: tfdt sets the time of its traf; the end of the timeline counts, a gap is a warning (Decision 4a)", "[mp4]") {
    {   // the second traf starts 5000 ticks later than the first ends
        const mb::Built b = mb::file_of(fragmented(mb::BaseMode::DefaultBaseIsMoof, -1));
        Bytes f = b.bytes;
        const size_t tfdt = find_type(f, "tfdt", 1);
        REQUIRE(get32(f, tfdt + 8) == 10 * 1024);
        put32(f, tfdt + 8, 10 * 1024 + 5000);
        const FileModel m = read(f);
        CHECK(m.audio.samples == 20 * 1024 + 5000);
        CHECK(has(m, Severity::Warning, "ends at 25480, the durations of the samples sum to 20480"));
        CHECK(same(exact(f, m).ranges, promised(b.manifest)));
    }
    {   // the second traf goes back in time: the end is the largest end of a traf
        const mb::Built b = mb::file_of(fragmented(mb::BaseMode::DefaultBaseIsMoof, -1));
        Bytes f = b.bytes;
        put32(f, find_type(f, "tfdt", 1) + 8, 0);
        const FileModel m = read(f);
        CHECK(m.audio.samples == 10 * 1024);
        CHECK(has(m, Severity::Warning, "ends at 10240"));
    }
    {   // without tfdt: the sum of the durations
        mb::MovieSpec spec = fragmented(mb::BaseMode::DefaultBaseIsMoof, -1);
        for (mb::FragmentSpec& fs : spec.fragments) fs.trafs[0].tfdt_version = -1;
        const FileModel m = read_and_check(mb::file_of(spec));
        CHECK(m.audio.samples == 20 * 1024);
        CHECK(m.audio.samples_exact);
        CHECK_FALSE(has(m, Severity::Warning, "timeline"));
    }
}

// Decision 4a, B4: corpus bytewise_frag_tfhd_defaults_dropped_trex_zero (every duration 0) gave 34608 samples (from mehd).
TEST_CASE("mp4 reader: fragmented files: samples of duration 0 are a warning and make the duration inexact (Decision 4a)", "[mp4]") {
    mb::MovieSpec spec = fragmented(mb::BaseMode::DefaultBaseIsMoof, 0);
    for (mb::Sample& s : spec.tracks[0].samples) s.duration = 0;
    const mb::Built b = mb::file_of(spec);
    const FileModel m = read(b.bytes);
    CHECK(m.audio.samples == 0);
    CHECK_FALSE(m.audio.samples_exact);
    CHECK(has(m, Severity::Warning, "20 samples of the fragments have the duration 0"));
    CHECK(same(exact(b.bytes, m).ranges, promised(b.manifest)));   // the samples are there for the digest
}

// Decision 17: corpus bytewise_frag_samples_before_moof / _frag_samples_outside_mdat had no digest (-107); the sample tables were read so already.
TEST_CASE("mp4 reader: samples of the fragments inside the file but outside every mdat count, with a warning (Decision 17)", "[mp4]") {
    const mb::Built b = mb::file_of(fragmented(mb::BaseMode::DefaultBaseIsMoof, -1));
    Bytes f = b.bytes;
    const size_t trun = find_type(f, "trun", 1);   // the second run of the first traf: version/flags, count, data_offset
    put32(f, trun + 12, 0);                         // its data start at the moof
    const FileModel m = read(f);
    CHECK(has(m, Severity::Warning, "lie outside every 'mdat'"));
    CHECK(m.audio.samples == 20 * 1024);
    CHECK(m.audio.samples_exact);
    const ag4::AudioRanges r = exact(f, m);
    REQUIRE(r.ranges.size() >= 2);
    CHECK(r.ranges[1].offset == find_type(f, "moof") - 4);
    CHECK(r.ranges[1].length == 4 * 6);
    // a sample past the end of the file still refuses the digest
    put32(f, trun + 12, 0x7FFFFFF0);
    const FileModel p = read(f);
    CHECK(has(p, Severity::Warning, "cannot all be located"));
    CHECK(exact_status(f, p) == AG4_INVALID_STRUCTURE);
}

// Decision 12: corpus bytewise_itunsmpb_absurd_delay (delay = padding = 2147483647) and _delay_exceeds_total were used as they were.
TEST_CASE("mp4 reader: an iTunSMPB whose delay and padding exceed the samples is not used; the next source applies (Decision 12)", "[mp4]") {
    const auto smpb = [](const char* text) { return mb::udta({mb::itunes_meta({mb::freeform_text("com.apple.iTunes", "iTunSMPB", text)})}); };
    {   // 20480 samples: 0x4F00 + 0x200 = 20736 do not fit; 0x4F00 + 0x100 = 20480 do
        mb::MovieSpec spec = movie({tr::aac(aac_lc())});
        spec.moov_extra = smpb(" 00000000 00004F00 00000200 0000000000005000");
        const FileModel m = read_and_check(mb::file_of(spec));
        CHECK(m.audio.encoder_delay == 0);
        CHECK(m.audio.encoder_padding == 0);
        CHECK(has(m, Severity::Warning, "exceed the 20480 samples of the track: not used"));
        spec.moov_extra = smpb(" 00000000 00004F00 00000100 0000000000005000");
        const FileModel k = read_and_check(mb::file_of(spec));
        CHECK(k.audio.encoder_delay == 0x4F00);
        CHECK(k.audio.encoder_padding == 0x100);
        CHECK_FALSE(has(k, Severity::Warning, "iTunSMPB"));
    }
    {   // Opus: the pre-skip is the next source
        mb::Dops d;
        d.pre_skip = 312;
        mb::MovieSpec spec = movie({tr::opus(d)});
        spec.moov_extra = smpb(" 00000000 7FFFFFFF 7FFFFFFF 0000000000005000");
        const FileModel m = read_and_check(mb::file_of(spec));
        CHECK(m.audio.encoder_delay == 312);
        CHECK(m.audio.encoder_padding == 0);
        CHECK(has(m, Severity::Warning, "not used"));
    }
}

// Decision 15: corpus bytewise_ilst_at_moov_direct, _ilst_at_udta_direct, _ilst_at_mdia_meta (not read before as well, without a word).
TEST_CASE("mp4 reader: an ilst directly in moov or udta, or in mdia/meta, is not read, with an Info (Decision 15)", "[mp4]") {
    const std::vector<mb::Part> items = {mb::text_item(mb::cc("nam"), "Misplaced")};
    {
        mb::MovieSpec spec = movie({tr::aac(aac_lc())});
        spec.moov_extra = mb::ilst(items);
        const FileModel m = read_and_check(mb::file_of(spec));
        CHECK(count_tags(m, TagType::Mp4Ilst) == 0);
        CHECK(has(m, Severity::Info, "an 'ilst' directly in 'moov' is not read"));
    }
    {
        mb::MovieSpec spec = movie({tr::aac(aac_lc())});
        spec.moov_extra = mb::udta({mb::ilst(items)});
        const FileModel m = read_and_check(mb::file_of(spec));
        CHECK(count_tags(m, TagType::Mp4Ilst) == 0);
        CHECK(has(m, Severity::Info, "an 'ilst' directly in 'udta' is not read"));
    }
    {   // a meta with an ilst at the end of mdia (the movie behind the mdat, so no chunk offset moves)
        mb::MovieSpec spec = movie({tr::aac(aac_lc())});
        spec.mdat_first = true;
        Bytes f = mb::file_of(spec).bytes;
        const Bytes meta = mb::itunes_meta(items).bytes;
        const size_t moov = find_type(f, "moov") - 4, trak = find_type(f, "trak") - 4, mdia = find_type(f, "mdia") - 4;
        const size_t end = mdia + get32(f, mdia);
        for (const size_t at : {moov, trak, mdia}) put32(f, at, get32(f, at) + static_cast<uint32_t>(meta.size()));
        f.insert(f.begin() + static_cast<std::ptrdiff_t>(end), meta.begin(), meta.end());
        const FileModel m = read(f);
        CHECK(count_tags(m, TagType::Mp4Ilst) == 0);
        CHECK(has(m, Severity::Info, "an 'ilst' in 'mdia/meta' is not read"));
        CHECK(m.audio.samples == 20 * 1024);
    }
}

// Decision 7 in the reader: corpus bytewise_meta_hdlr_last / _meta_no_hdlr (title, artist, album, year missing in AG4 before; mutagen and AG3 read them).
TEST_CASE("mp4 reader: a meta whose hdlr is behind the items, or that has none, is read (Decision 7)", "[mp4]") {
    const Bytes ilst = mb::ilst({mb::text_item(mb::cc("nam"), "Late Title")}).bytes;
    {
        mb::MovieSpec spec = movie({tr::aac(aac_lc())});
        spec.moov_extra = mb::udta({mb::raw(mb::full_box("meta", 0, 0, mb::cat({ilst, mb::hdlr_meta("mdir", true)})))});
        const FileModel m = read_and_check(mb::file_of(spec));
        CHECK(field(m, Field::Title) == "Late Title");
        CHECK(has(m, Severity::Info, "fill the box only behind version and flags"));
        CHECK_FALSE(has(m, Severity::Warning, ""));
    }
    {
        mb::MovieSpec spec = movie({tr::aac(aac_lc())});
        spec.moov_extra = mb::udta({mb::raw(mb::full_box("meta", 0, 0, ilst))});
        const FileModel m = read_and_check(mb::file_of(spec));
        CHECK(field(m, Field::Title) == "Late Title");
        CHECK(has(m, Severity::Info, "has no 'hdlr': its 'ilst' is read as iTunes metadata"));
        CHECK_FALSE(has(m, Severity::Warning, ""));
    }
}

// Decision 8 in the reader: corpus bytewise_lpcm_without_qt_brand.mov read 1 Hz, 3 channels, 6 samples (ffprobe 44100 Hz, 2 channels).
TEST_CASE("mp4 reader: an lpcm sound description of version 2 in a file without the brand qt reads its rate and channels (Decision 8)", "[mp4]") {
    tr::Pcm p;
    p.format = "lpcm";
    p.qt_version = 2;
    p.frames = 3000;
    p.iso = true;
    const mb::Built b = mb::file_of(movie({tr::pcm(p)}));
    const FileModel m = read_and_check(b);
    CHECK(m.format.codec == Codec::Pcm);
    CHECK(m.audio.sample_rate == 44100);
    CHECK(m.audio.channels == 2);
    CHECK(m.audio.bits_per_sample == 16);
    CHECK(m.audio.samples == 3000);
    CHECK(has(m, Severity::Info, "in the QuickTime layout (as FFmpeg)"));
}

// Decision 13 (as built, confirmed 2026-10-15; corpus bytewise_child_past_parent_stbl / _trak): a box past its parent is not read, no partial tables.
TEST_CASE("mp4 reader: an stbl or a trak that runs past its parent is not read (Decision 13)", "[mp4]") {
    mb::MovieSpec spec = movie({tr::aac(aac_lc())});
    spec.mdat_first = true;   // the moov is the last box: a box one byte too long runs past its parent, not past the file
    const Bytes good = mb::file_of(spec).bytes;
    {
        Bytes f = good;
        const size_t stbl = find_type(f, "stbl") - 4;
        put32(f, stbl, get32(f, stbl) + 1);
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "box 'stbl' declares size"));
        CHECK(has(m, Severity::Warning, "no sample description"));
        CHECK(m.format.codec == Codec::Unknown);
        CHECK(m.audio.sample_rate == 0);
        CHECK(m.audio.samples == 0);
        CHECK(exact_status(f, m) == AG4_INVALID_STRUCTURE);
    }
    {
        Bytes f = good;
        const size_t trak = find_type(f, "trak") - 4;
        put32(f, trak, get32(f, trak) + 1);
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "box 'trak' declares size"));
        CHECK(has(m, Severity::Warning, "no audio track"));
        CHECK(m.format.codec == Codec::Unknown);
    }
}

// Decision 18 (as built, confirmed 2026-10-15; corpus bytewise_mdat_size0_inside_file, the elng files): an mdat of size 0 in front of the moov
// swallows it (InvalidStructure); elng is not read and not reported.
TEST_CASE("mp4 reader: an mdat of size 0 in front of the moov; elng is ignored (Decision 18)", "[mp4]") {
    mb::MovieSpec spec = movie({tr::aac(aac_lc())});
    spec.mdat_first = true;
    const Bytes good = mb::file_of(spec).bytes;
    {
        Bytes f = good;
        put32(f, find_type(f, "mdat") - 4, 0);
        CHECK(read_status(f) == AG4_INVALID_STRUCTURE);
    }
    {
        Bytes f = good;
        const Bytes elng = mb::full_box("elng", 0, 0, mb::cstr("en-US"));
        const size_t moov = find_type(f, "moov") - 4, trak = find_type(f, "trak") - 4, mdia = find_type(f, "mdia") - 4;
        const size_t end = mdia + get32(f, mdia);
        for (const size_t at : {moov, trak, mdia}) put32(f, at, get32(f, at) + static_cast<uint32_t>(elng.size()));
        f.insert(f.begin() + static_cast<std::ptrdiff_t>(end), elng.begin(), elng.end());
        const FileModel m = read(f);
        CHECK(m.diagnostics.entries().empty());
        CHECK(m.audio.samples == 20 * 1024);
    }
}
