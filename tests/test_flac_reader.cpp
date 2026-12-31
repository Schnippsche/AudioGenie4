// SPDX-License-Identifier: LGPL-2.1-or-later
// The FLAC reader on files of the builder (tests/support/flac_builder.hpp, written from RFC 9639 and checked against ffprobe and libFLAC) and on
// the examples of RFC 9639 appendix D.  Every expected value comes from the parameters the builder was given (the samples it wrote, the sizes of
// the blocks and frames) or from the RFC, never from the reader.  Every model is checked for a consistent layout that covers every byte,
// consistent tags and valid ranges, and so are the exact ranges.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/flac_reader.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "tags/fields.hpp"
#include "support/flac_builder.hpp"
#include "support/id3v2_builder.hpp"

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace fb = testsupport::flacb;
namespace ib = id3v2_builder;
using ag4::ChannelMode;
using ag4::Codec;
using ag4::Container;
using ag4::FileModel;
using ag4::LayoutNode;
using ag4::Severity;
using ag4::TagType;
using ag4::Understanding;

namespace {

constexpr uint64_t kHead = 4 + 4 + 34;   // "fLaC", the STREAMINFO block

void check_model(const FileModel& m, uint64_t size) {
    CHECK(ag4::layout_is_consistent(m.layout, size));
    CHECK(ag4::layout_covered_bytes(m.layout) == size);
    CHECK(ag4::tags_consistent(m, size));
    CHECK(ag4::ranges_valid(m.audio_ranges, size));
}

FileModel read(const ag4::ByteSource& src, const ag4::ReaderOptions& o = {}) {
    FileModel m = ag4::read_flac(src, o);
    check_model(m, src.size());
    return m;
}

FileModel read(const fb::Bytes& b, const ag4::ReaderOptions& o = {}) {
    const ag4::MemorySource s(b);
    return read(s, o);
}

int status_of(const fb::Bytes& b, const ag4::ReaderOptions& o = {}) {
    try {
        read(b, o);
    } catch (const ag4::Failure& e) {
        return e.status();
    }
    return 0;
}

ag4::AudioRanges exact(const fb::Bytes& b, const FileModel& m) {
    const ag4::MemorySource s(b);
    const ag4::AudioRanges r = ag4::compute_flac_audio_ranges(s, m, ag4::Limits{});
    CHECK(r.exact);
    CHECK(ag4::ranges_valid(r, b.size()));
    return r;
}

bool has(const FileModel& m, Severity s, std::string_view text) {
    for (const ag4::Diagnostic& d : m.diagnostics.entries())
        if (d.severity == s && d.text.find(text) != std::string::npos) return true;
    return false;
}

const ag4::Diagnostic* find(const FileModel& m, std::string_view text) {
    for (const ag4::Diagnostic& d : m.diagnostics.entries())
        if (d.text.find(text) != std::string::npos) return &d;
    return nullptr;
}

size_t warnings(const FileModel& m) {
    size_t n = 0;
    for (const ag4::Diagnostic& d : m.diagnostics.entries())
        if (d.severity == Severity::Warning) ++n;
    return n;
}

std::vector<std::string> names(const LayoutNode& n) {
    std::vector<std::string> r;
    for (const LayoutNode& c : n.children) r.push_back(c.name);
    return r;
}

const LayoutNode* child(const LayoutNode& n, std::string_view name, size_t which = 0) {
    for (const LayoutNode& c : n.children)
        if (c.name == name && which-- == 0) return &c;
    return nullptr;
}

fb::StreamSpec spec_of(uint32_t rate, unsigned channels, unsigned bits, uint64_t total = 5000, uint32_t block = 4096) {
    fb::StreamSpec s;
    s.rate = rate;
    s.channels = channels;
    s.bits = bits;
    s.total_samples = total;
    s.block_size = block;
    s.set_md5 = false;
    return s;
}

uint64_t written(const fb::Audio& a) { return a.samples.empty() ? 0 : a.samples[0].size(); }

// The bytes a block takes: header and payload.
uint64_t stored(const fb::Block& b) { return 4 + b.payload.size(); }

// The offset of the extra block `index` behind STREAMINFO.
uint64_t offset_of(const std::vector<fb::Block>& extra, size_t index) {
    uint64_t at = kHead;
    for (size_t i = 0; i < index; ++i) at += stored(extra[i]);
    return at;
}

fb::Bytes text_bytes(std::string_view s) {
    fb::Bytes b;
    fb::detail::put_text(b, s);
    return b;
}

fb::Bytes cat(std::initializer_list<fb::Bytes> parts) {
    fb::Bytes r;
    for (const fb::Bytes& p : parts) r.insert(r.end(), p.begin(), p.end());
    return r;
}

fb::Bytes from_hex(std::string_view text) {
    fb::Bytes out;
    int pending = -1;
    for (char c : text) {
        int v;
        if (c >= '0' && c <= '9')
            v = c - '0';
        else if (c >= 'a' && c <= 'f')
            v = c - 'a' + 10;
        else
            continue;
        if (pending < 0) {
            pending = v;
        } else {
            out.push_back(static_cast<std::byte>(pending * 16 + v));
            pending = -1;
        }
    }
    return out;
}

// The examples of RFC 9639 appendix D (D.1, D.2, D.3), as the RFC prints them.
constexpr std::string_view kExample1 =
    "664c 6143 8000 0022 1000 1000  0000 0f00 000f 0ac4 42f0 0000  0001 3e84 b418 07dc 6903 0758"
    "6a3d ad1a 2e0f fff8 6918 0000  bf03 58fd 0312 8baa 9a";
constexpr std::string_view kExample2 =
    "664c 6143 0000 0022 0010 0010  0000 1700 0044 0ac4 42f0 0000  0013 d5b0 5649 75e9 8b8d 8b93"
    "0422 757b 8103 0300 0012 0000  0000 0000 0000 0000 0000 0000  0000 0010 0400 003a 2000 0000"
    "7265 6665 7265 6e63 6520 6c69  6246 4c41 4320 312e 332e 3320  3230 3139 3038 3034 0100 0000"
    "0e00 0000 5449 544c 453d d7a9  d79c d795 d79d 8100 0006 0000  0000 0000"
    "fff8 6998 000f 9912  0867 0162 3d14 4299 8f5d f70d  6fe0 0c17 caeb 2100 0ee7 a77a"
    "24a1 590c 1217 b603 097b 784f  aa9a 33d2 85e0 70ad 5b1b 4851  b401 0d99 d2cd 1a68 f1e6 b810"
    "fff8 6918 0102 a402 c382 c40b  c14a 03ee 48dd 03b6 7c13 30";
constexpr std::string_view kExample3 =
    "664c 6143 8000 0022 1000 1000  0000 1f00 001f 07d0 0070 0000  0018 f8f9 e396 f5cb cfc6 dc80"
    "7f99 7790 6b32 fff8 6802 0017  e944 004f 6f31 3d10 47d2 27cb  6d09 0831 452b dc28 2222 8057  a3";

}  // namespace

// ---- the stream and its properties (Decision 4)

TEST_CASE("flac reader: a fixed block size stream takes its values from STREAMINFO", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 10000, 4096));
    const fb::Bytes f = fb::stream_of(a);
    const FileModel m = read(f);
    CHECK(m.format.container == Container::Flac);
    CHECK(m.format.codec == Codec::Flac);
    CHECK(m.format.raw_codec_id == 0);
    CHECK(m.format.confidence == 100);
    CHECK(m.audio.sample_rate == 44100);
    CHECK(m.audio.channels == 2);
    CHECK(m.audio.bits_per_sample == 16);
    CHECK(m.audio.mode == ChannelMode::Stereo);
    CHECK(m.audio.speaker_mask == 0x3);
    CHECK(m.audio.samples == 10000);
    CHECK(m.audio.samples_exact);
    CHECK(m.audio.vbr);
    CHECK(m.audio.encoder_delay == 0);
    CHECK(m.audio.encoder_padding == 0);
    const uint64_t audio = a.frames.size();
    CHECK(m.audio.bitrate_average == audio * 8 * 44100 / 10000);
    CHECK(m.audio.bitrate_nominal == m.audio.bitrate_average);
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].offset == kHead);
    CHECK(m.audio_ranges.ranges[0].length == audio);
    CHECK_FALSE(m.audio_ranges.exact);
    CHECK(m.audio_ranges.limit == f.size());
    CHECK(names(m.layout) == std::vector<std::string>{"fLaC", "STREAMINFO", "audio"});
    CHECK(child(m.layout, "STREAMINFO")->range.length == 38);
    CHECK(m.tags.empty());
    CHECK(warnings(m) == 0);
}

TEST_CASE("flac reader: a variable block size stream", "[flac-reader]") {
    fb::StreamSpec s = spec_of(48000, 2, 24);
    s.block_sizes = {4096, 1000, 2000, 16, 700};
    const fb::Audio a = fb::audio(s);
    const FileModel m = read(fb::stream_of(a));
    CHECK(m.audio.samples == 4096 + 1000 + 2000 + 16 + 700);
    CHECK(m.audio.samples_exact);
    CHECK(m.audio.sample_rate == 48000);
    CHECK(m.audio.bits_per_sample == 24);
    CHECK(warnings(m) == 0);
}

TEST_CASE("flac reader: total samples 0 are taken from the last frame", "[flac-reader]") {
    SECTION("fixed block size, a shorter last frame") {
        fb::StreamSpec s = spec_of(44100, 2, 16, 4096 * 2 + 100, 4096);
        s.streaminfo_total = false;
        const fb::Audio a = fb::audio(s);
        REQUIRE(a.info.total_samples == 0);
        const FileModel m = read(fb::stream_of(a));
        CHECK(m.audio.samples == written(a));
        CHECK(m.audio.samples == 4096 * 2 + 100);
        CHECK(m.audio.samples_exact);
        CHECK(warnings(m) == 0);
    }
    SECTION("fixed block size, 300 frames: a two-byte frame number") {
        fb::StreamSpec s = spec_of(8000, 1, 8, 16 * 300, 16);
        s.kind = fb::FrameSpec::Constant;
        s.streaminfo_total = false;
        const fb::Audio a = fb::audio(s);
        const FileModel m = read(fb::stream_of(a));
        CHECK(m.audio.samples == 16 * 300);
        CHECK(m.audio.samples_exact);
    }
    SECTION("variable block size") {
        fb::StreamSpec s = spec_of(44100, 2, 16);
        s.block_sizes = {4096, 1000, 2000, 16, 700};
        s.streaminfo_total = false;
        const fb::Audio a = fb::audio(s);
        const FileModel m = read(fb::stream_of(a));
        CHECK(m.audio.samples == written(a));
        CHECK(m.audio.samples == 7812);
        CHECK(m.audio.samples_exact);
    }
    SECTION("variable block size, every code of table 14") {
        fb::StreamSpec s = spec_of(44100, 1, 8);
        s.block_sizes = {192, 576, 1152, 2304, 4608, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 100, 1000, 16, 70};
        s.kind = fb::FrameSpec::Constant;
        s.streaminfo_total = false;
        const fb::Audio a = fb::audio(s);
        const FileModel m = read(fb::stream_of(a));
        CHECK(m.audio.samples == written(a));
        CHECK(m.audio.samples_exact);
    }
}

TEST_CASE("flac reader: total samples 0 without a usable frame leave the duration unknown", "[flac-reader]") {
    fb::StreamSpec s = spec_of(44100, 2, 16, 4096 * 64, 4096);
    s.streaminfo_total = false;
    const fb::Audio a = fb::audio(s);
    SECTION("the first frame header is broken") {
        fb::Bytes f = fb::stream_of(a);
        f[kHead + 4] ^= std::byte{0xFF};   // the coded number: the CRC-8 fails
        const FileModel m = read(f);
        CHECK(m.audio.samples == 0);
        CHECK_FALSE(m.audio.samples_exact);
        CHECK(m.audio.bitrate_average == 0);
        CHECK(has(m, Severity::Warning, "no valid frame header"));
        CHECK(has(m, Severity::Warning, "the duration is unknown"));
        REQUIRE(m.audio_ranges.ranges.size() == 1);
        CHECK(m.audio_ranges.ranges[0].offset == kHead);   // the range starts there anyway (Decision 5)
    }
    SECTION("no frame header within the scan limit") {
        ag4::ReaderOptions o;
        o.limits.max_scan_without_structure = 1000;   // a frame is about 16 KiB: the last header lies further from the end
        const FileModel m = read(fb::stream_of(a), o);
        CHECK(m.audio.samples == 0);
        CHECK_FALSE(m.audio.samples_exact);
        CHECK(has(m, Severity::Warning, "no last frame is found"));
    }
}

TEST_CASE("flac reader: 1 to 8 channels with the default channel order of RFC 9639 9.1.3", "[flac-reader]") {
    // the WAVEFORMATEXTENSIBLE masks of 9.1.3: mono; L R; L R C; FL FR BL BR; FL FR FC BL BR; + LFE; FL FR FC LFE BC SL SR; FL FR FC LFE BL BR SL SR
    const uint32_t masks[9] = {0, 0x4, 0x3, 0x7, 0x33, 0x37, 0x3F, 0x70F, 0x63F};
    for (unsigned ch = 1; ch <= 8; ++ch) {
        CAPTURE(ch);
        const FileModel m = read(fb::stream_of(fb::audio(spec_of(48000, ch, 16, 3000))));
        CHECK(m.audio.channels == ch);
        CHECK(m.audio.speaker_mask == masks[ch]);
        CHECK(m.audio.mode == (ch == 1 ? ChannelMode::Mono : ch == 2 ? ChannelMode::Stereo : ChannelMode::Multichannel));
        CHECK(m.audio.samples == 3000);
        CHECK(warnings(m) == 0);
    }
}

TEST_CASE("flac reader: the channel mask field replaces the default order (RFC 9639 8.6.2)", "[flac-reader]") {
    const fb::Audio a6 = fb::audio(spec_of(48000, 6, 16, 3000));
    SECTION("upper case") {
        const FileModel m = read(fb::stream_of(a6, {fb::vorbis_comment("v", {"WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0x60F"})}));
        CHECK(m.audio.speaker_mask == 0x60F);
        CHECK(warnings(m) == 0);
    }
    SECTION("lower case name, upper case prefix") {
        const FileModel m = read(fb::stream_of(a6, {fb::vorbis_comment("v", {"TITLE=x", "waveformatextensible_channel_mask=0X3f"})}));
        CHECK(m.audio.speaker_mask == 0x3F);
    }
    SECTION("malformed: a warning, the default") {
        const fb::Audio a4 = fb::audio(spec_of(48000, 4, 16, 3000));
        const FileModel m = read(fb::stream_of(a4, {fb::vorbis_comment("v", {"WAVEFORMATEXTENSIBLE_CHANNEL_MASK=33"})}));
        CHECK(m.audio.speaker_mask == 0x33);
        CHECK(has(m, Severity::Warning, "the default channel order is used"));
    }
}

TEST_CASE("flac reader: bit depths 4 to 32", "[flac-reader]") {
    for (unsigned bits : {4u, 8u, 12u, 16u, 20u, 24u, 32u}) {
        CAPTURE(bits);
        const FileModel m = read(fb::stream_of(fb::audio(spec_of(44100, 1, bits))));
        CHECK(m.audio.bits_per_sample == bits);
        CHECK(m.audio.samples == 5000);
        CHECK(warnings(m) == 0);
    }
}

TEST_CASE("flac reader: uncommon sample rates and block sizes", "[flac-reader]") {
    struct Case {
        uint32_t rate;
        uint32_t block;
    };
    // the kHz form, the Hz form, the Hz/10 form, the largest Hz/10 value, a rate only STREAMINFO holds; 8-bit and 16-bit uncommon block sizes
    for (const Case c : {Case{9000, 4096}, Case{11025, 4096}, Case{70010, 4096}, Case{655350, 4096}, Case{1000000, 4096}, Case{44100, 100},
                         Case{44100, 1000}, Case{44100, 16}}) {
        CAPTURE(c.rate, c.block);
        fb::StreamSpec s = spec_of(c.rate, 1, 16, 4000, c.block);
        s.streaminfo_total = false;   // the last frame has to parse with these codes
        const fb::Audio a = fb::audio(s);
        const FileModel m = read(fb::stream_of(a));
        CHECK(m.audio.sample_rate == c.rate);
        CHECK(m.audio.samples == 4000);
        CHECK(m.audio.samples_exact);
        CHECK(warnings(m) == 0);
    }
}

// ---- the metadata blocks (Decision 7)

TEST_CASE("flac reader: seektable, cuesheet, application, padding and reserved types are leaves", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    const std::vector<fb::Block> extra{
        fb::seektable({fb::SeekPoint{0, 0, 4096}, fb::SeekPoint{4096, a.frame_offsets[1], 4096}, fb::placeholder_seek_point()}),
        fb::cuesheet("", 0, false, {fb::CueTrack{0, 1, "", false, false, {fb::CueIndex{0, 1}}}, fb::CueTrack{8192, 255, "", false, false, {}}}),
        fb::application("ATCH", text_bytes("data")),
        fb::block(9, fb::Bytes(5, std::byte{7})),
        fb::padding(100)};
    const fb::Bytes f = fb::stream_of(a, extra);
    const FileModel m = read(f);
    CHECK(names(m.layout) == std::vector<std::string>{"fLaC", "STREAMINFO", "SEEKTABLE", "CUESHEET", "APPLICATION", "block type 9", "PADDING", "audio"});
    for (size_t i = 0; i < extra.size(); ++i) {
        const LayoutNode& n = m.layout.children[2 + i];
        CHECK(n.range.offset == offset_of(extra, i));
        CHECK(n.range.length == stored(extra[i]));
        CHECK(n.state == (i == 3 ? Understanding::Opaque : Understanding::Understood));
    }
    CHECK(m.layout.children.back().range.offset == offset_of(extra, extra.size()));
    CHECK(warnings(m) == 0);
    CHECK(has(m, Severity::Info, "reserved type 9"));
    CHECK(m.tags.empty());
}

TEST_CASE("flac reader: the problems of SEEKTABLE and CUESHEET are warnings at their block", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    const std::vector<fb::Block> extra{fb::seektable({fb::SeekPoint{4096, 100, 4096}, fb::SeekPoint{0, 0, 4096}}), fb::cuesheet("", 0, false, {})};
    const FileModel m = read(fb::stream_of(a, extra));
    bool seek = false, cue = false;
    for (const ag4::Diagnostic& d : m.diagnostics.entries()) {
        if (d.structure_path == "fLaC/SEEKTABLE" && d.position == offset_of(extra, 0) && d.severity == Severity::Warning) seek = true;
        if (d.structure_path == "fLaC/CUESHEET" && d.position == offset_of(extra, 1) && d.severity == Severity::Warning) cue = true;
    }
    CHECK(seek);
    CHECK(cue);
}

TEST_CASE("flac reader: a CUESHEET whose tracks do not fit is damaged", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    fb::Block cue = fb::cuesheet("", 0, false, {fb::CueTrack{0, 1, "", false, false, {fb::CueIndex{0, 1}}}});
    cue.payload.resize(cue.payload.size() - 5);
    const FileModel m = read(fb::stream_of(a, {cue}));
    CHECK(child(m.layout, "CUESHEET")->state == Understanding::Damaged);
    CHECK(has(m, Severity::Warning, "do not fit"));
}

TEST_CASE("flac reader: STREAMINFO problems are warnings with the block's position", "[flac-reader]") {
    fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    a.info.min_block = 8;   // below 16 (8.2)
    const FileModel m = read(fb::stream_of(a));
    const ag4::Diagnostic* d = find(m, "a block size below 16");
    REQUIRE(d != nullptr);
    CHECK(d->severity == Severity::Warning);
    CHECK(d->position == 4);
    CHECK(d->structure_path == "fLaC/STREAMINFO");
}

TEST_CASE("flac reader: a second STREAMINFO, SEEKTABLE or VORBIS_COMMENT: the first counts", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    fb::StreamInfo other = a.info;
    other.total_samples = 1;
    other.rate = 8000;
    const std::vector<fb::Block> extra{fb::vorbis_comment("first", {"TITLE=One"}),
                                       fb::seektable({fb::SeekPoint{0, 0, 4096}}),
                                       fb::streaminfo_block(other),
                                       fb::seektable({fb::SeekPoint{0, 0, 4096}}),
                                       fb::vorbis_comment("second", {"TITLE=Two"})};
    const FileModel m = read(fb::stream_of(a, extra));
    CHECK(m.audio.samples == 8192);
    CHECK(m.audio.sample_rate == 44100);
    REQUIRE(m.tags.size() == 1);
    CHECK(m.tags[0].type == TagType::VorbisComment);
    CHECK(m.tags[0].items[0].texts == std::vector<std::string>{"first"});
    CHECK(m.tags[0].items[1].texts == std::vector<std::string>{"One"});
    CHECK(has(m, Severity::Warning, "a second STREAMINFO block"));
    CHECK(has(m, Severity::Warning, "a second SEEKTABLE block"));
    CHECK(has(m, Severity::Warning, "a second VORBIS_COMMENT block"));
    CHECK(child(m.layout, "STREAMINFO", 1)->state == Understanding::Opaque);
    CHECK(child(m.layout, "SEEKTABLE", 1)->state == Understanding::Opaque);
    CHECK(child(m.layout, "VORBIS_COMMENT", 1)->state == Understanding::Opaque);
    CHECK(child(m.layout, "VORBIS_COMMENT", 1)->range.offset == offset_of(extra, 4));
}

TEST_CASE("flac reader: the Vorbis comment is a tag with every field as an item", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    const std::vector<fb::Block> extra{fb::padding(10), fb::vorbis_comment("vendor", {"TITLE=T", "ARTIST=A", "ARTIST=B"})};
    const FileModel m = read(fb::stream_of(a, extra));
    REQUIRE(m.tags.size() == 1);
    const ag4::TagInstance& t = m.tags[0];
    CHECK(t.type == TagType::VorbisComment);
    CHECK(t.position == ag4::TagPosition::Inside);
    CHECK(t.range.offset == offset_of(extra, 1) + 4);
    CHECK(t.range.length == extra[1].payload.size());
    REQUIRE(t.items.size() == 4);
    CHECK(t.items[0].key.empty());
    CHECK(t.items[3].key == "ARTIST");
    CHECK(t.items[3].texts == std::vector<std::string>{"B"});
    CHECK(t.id == 1);   // assign_ids ran
    const LayoutNode* block = child(m.layout, "VORBIS_COMMENT");
    REQUIRE(block != nullptr);
    CHECK(block->range.offset == offset_of(extra, 1));
    CHECK(names(*block) == std::vector<std::string>{"header", "vorbis comment"});
    // vendor: 4 + 6; the count: 4; the fields: 4 + 7, 4 + 8, 4 + 8
    const LayoutNode& vc = block->children[1];
    CHECK(names(vc) == std::vector<std::string>{"vendor", "field count", "TITLE", "ARTIST", "ARTIST"});
    CHECK(vc.children[1].range.offset == t.range.offset + 10);
    CHECK(vc.children[1].range.length == 4);
    CHECK(vc.children[4].range.length == 12);
    CHECK(warnings(m) == 0);
}

TEST_CASE("flac reader: a damaged Vorbis comment keeps its fields and its leaf is damaged", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    const FileModel m = read(fb::stream_of(a, {fb::vorbis_comment("v", {"TITLE=T"}, 3)}));   // the count says 3 fields
    REQUIRE(m.tags.size() == 1);
    CHECK(m.tags[0].damaged);
    CHECK(m.tags[0].items.size() == 2);
    CHECK(child(m.layout, "VORBIS_COMMENT")->state == Understanding::Damaged);
}

TEST_CASE("flac reader: a field count far beyond the VORBIS_COMMENT block is damage, not a limit (M2.6g D4)", "[flac-reader]") {
    // the same rule as in an Ogg comment packet: the fields that are there are read with a warning; LimitExceeded before
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    for (const uint32_t count : {100000u, 0xFFFFFFFFu}) {
        const FileModel m = read(fb::stream_of(a, {fb::vorbis_comment("v", {"TITLE=T", "ARTIST=A"}, count)}));
        REQUIRE(m.tags.size() == 1);
        CHECK(m.tags[0].damaged);
        CHECK(m.tags[0].items.size() == 3);
        CHECK(child(m.layout, "VORBIS_COMMENT")->state == Understanding::Damaged);
        CHECK(warnings(m) >= 1);
        CHECK(m.audio.sample_rate == 44100);
    }
}

// ---- the pictures (Decisions 6 and 7)

namespace {

const fb::Bytes kImage = text_bytes("\x89PNG\r\n\x1a\n-not-a-real-image-");

// The offset of the image data inside a PICTURE block payload at `payload`.
uint64_t data_offset(uint64_t payload, std::string_view mime, std::string_view description) {
    return payload + 4 + 4 + mime.size() + 4 + description.size() + 16 + 4;
}

}  // namespace

TEST_CASE("flac reader: one PICTURE block is the item of a FlacPictures tag", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    const std::vector<fb::Block> extra{fb::vorbis_comment("v", {"TITLE=T"}), fb::picture(3, "image/png", "Cover", 1, 2, 24, 0, kImage)};
    const FileModel m = read(fb::stream_of(a, extra));
    REQUIRE(m.tags.size() == 2);
    CHECK(m.tags[0].type == TagType::VorbisComment);
    const ag4::TagInstance& t = m.tags[1];
    CHECK(t.type == TagType::FlacPictures);
    CHECK(t.position == ag4::TagPosition::Inside);
    CHECK(t.range.offset == offset_of(extra, 1));
    CHECK(t.range.length == stored(extra[1]));
    REQUIRE(t.items.size() == 1);
    CHECK(t.items[0].kind == ag4::ItemKind::Picture);
    REQUIRE(m.pictures.size() == 1);
    const ag4::PictureInfo& p = m.pictures[0];
    CHECK(p.tag_index == 1);
    CHECK(p.item_index == 0);
    CHECK(p.tag_id == t.id);
    CHECK(p.item_id == t.items[0].id);
    CHECK(p.type == ag4::PictureType::FrontCover);
    CHECK(p.mime == "image/png");
    CHECK(p.description == "Cover");
    CHECK(p.data.offset == data_offset(offset_of(extra, 1) + 4, "image/png", "Cover"));
    CHECK(p.data.length == kImage.size());
    CHECK_FALSE(p.linked);
    const LayoutNode* pics = child(m.layout, "pictures");
    REQUIRE(pics != nullptr);
    CHECK(pics->range.offset == t.range.offset);
    REQUIRE(pics->children.size() == 1);
    CHECK(names(pics->children[0]) == std::vector<std::string>{"header", "picture"});
    CHECK(warnings(m) == 0);
}

TEST_CASE("flac reader: adjacent PICTURE blocks are one tag, separated ones are two", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    SECTION("adjacent, one of them linked") {
        const std::vector<fb::Block> extra{fb::picture(3, "image/png", "", 0, 0, 0, 0, kImage),
                                           fb::picture(4, "-->", "Back", 0, 0, 0, 0, text_bytes("http://example.com/back.png"))};
        const FileModel m = read(fb::stream_of(a, extra));
        REQUIRE(m.tags.size() == 1);
        CHECK(m.tags[0].range.offset == offset_of(extra, 0));
        CHECK(m.tags[0].range.length == stored(extra[0]) + stored(extra[1]));
        REQUIRE(m.pictures.size() == 2);
        CHECK(m.pictures[0].item_index == 0);
        CHECK(m.pictures[1].item_index == 1);
        CHECK(m.pictures[1].tag_index == 0);
        CHECK(m.pictures[1].linked);
        CHECK(m.pictures[1].type == ag4::PictureType::BackCover);
        CHECK(m.pictures[1].data.length == 0);
        CHECK(child(m.layout, "pictures")->children.size() == 2);
    }
    SECTION("separated by a PADDING block") {
        const std::vector<fb::Block> extra{fb::picture(3, "image/png", "", 0, 0, 0, 0, kImage), fb::padding(8),
                                           fb::picture(4, "image/png", "", 0, 0, 0, 0, kImage)};
        const FileModel m = read(fb::stream_of(a, extra));
        REQUIRE(m.tags.size() == 2);
        CHECK(m.tags[0].type == TagType::FlacPictures);
        CHECK(m.tags[1].type == TagType::FlacPictures);
        CHECK(m.tags[0].range.end() == offset_of(extra, 1));
        CHECK(m.tags[1].range.offset == offset_of(extra, 2));
        REQUIRE(m.pictures.size() == 2);
        CHECK(m.pictures[0].tag_index == 0);
        CHECK(m.pictures[1].tag_index == 1);
        CHECK(m.pictures[1].item_index == 0);
        CHECK(names(m.layout) == std::vector<std::string>{"fLaC", "STREAMINFO", "pictures", "PADDING", "pictures", "audio"});
    }
    SECTION("the tags in the order of their blocks") {
        const std::vector<fb::Block> extra{fb::picture(3, "image/png", "", 0, 0, 0, 0, kImage), fb::vorbis_comment("v", {"TITLE=T"}),
                                           fb::picture(4, "image/png", "", 0, 0, 0, 0, kImage)};
        const FileModel m = read(fb::stream_of(a, extra));
        REQUIRE(m.tags.size() == 3);
        CHECK(m.tags[0].type == TagType::FlacPictures);
        CHECK(m.tags[1].type == TagType::VorbisComment);
        CHECK(m.tags[2].type == TagType::FlacPictures);
        CHECK(m.pictures[1].tag_index == 2);
    }
}

TEST_CASE("flac reader: a PICTURE block the codec refuses is a damaged leaf", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    fb::Block bad = fb::picture(3, "image/png", "", 0, 0, 0, 0, kImage);
    bad.payload.resize(20);   // the description length and everything behind are gone
    const FileModel m = read(fb::stream_of(a, {bad}));
    CHECK(m.tags.empty());
    CHECK(m.pictures.empty());
    CHECK(child(m.layout, "PICTURE")->state == Understanding::Damaged);
    CHECK(has(m, Severity::Warning, "the picture cannot be read"));
}

TEST_CASE("flac reader: limits.max_pictures_per_file and max_tags_per_file", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    const fb::Bytes f = fb::stream_of(a, {fb::picture(3, "image/png", "", 0, 0, 0, 0, kImage), fb::padding(1),
                                          fb::picture(4, "image/png", "", 0, 0, 0, 0, kImage)});
    ag4::ReaderOptions o;
    o.limits.max_pictures_per_file = 1;
    CHECK(status_of(f, o) == AG4_LIMIT_EXCEEDED);
    ag4::ReaderOptions t;
    t.limits.max_tags_per_file = 1;
    CHECK(status_of(f, t) == AG4_LIMIT_EXCEEDED);
    CHECK(status_of(f) == 0);
}

// ---- the walk and the structure

TEST_CASE("flac reader: a block past the end of the file is cut and damaged", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    const fb::Bytes f = fb::stream({fb::streaminfo_block(a.info), fb::block(1, fb::Bytes(10), true, 1000000)}, a.frames);
    const FileModel m = read(f);
    const LayoutNode* pad = child(m.layout, "PADDING");
    REQUIRE(pad != nullptr);
    CHECK(pad->state == Understanding::Damaged);
    CHECK(pad->range.offset == kHead);
    CHECK(pad->range.end() == f.size());
    CHECK(has(m, Severity::Warning, "runs past the end of the file"));
    CHECK(m.audio_ranges.ranges.empty());
    CHECK(m.audio_ranges.exact);
    CHECK(m.audio.samples == 8192);   // STREAMINFO still says so
}

TEST_CASE("flac reader: without a last flag the walk stops at the first frame", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    const fb::Bytes f = fb::stream({fb::block(0, fb::streaminfo(a.info), false)}, a.frames);
    const FileModel m = read(f);
    CHECK(has(m, Severity::Warning, "without a block marked as the last one"));
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].offset == kHead);
    CHECK(m.audio.samples == 8192);
    CHECK(names(m.layout) == std::vector<std::string>{"fLaC", "STREAMINFO", "audio"});
}

TEST_CASE("flac reader: STREAMINFO missing, not first or too short; no fLaC", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    CHECK(status_of(fb::stream({fb::padding(4)}, a.frames)) == AG4_INVALID_STRUCTURE);
    CHECK(status_of(fb::stream({fb::padding(4), fb::streaminfo_block(a.info)}, a.frames)) == AG4_INVALID_STRUCTURE);
    CHECK(status_of(fb::stream({fb::padding(40), fb::streaminfo_block(a.info)}, a.frames)) == AG4_INVALID_STRUCTURE);   // long enough for 34 bytes
    CHECK(status_of(fb::stream({fb::vorbis_comment("v", {}), fb::streaminfo_block(a.info)}, a.frames)) == AG4_INVALID_STRUCTURE);
    fb::Bytes short_info = fb::streaminfo(a.info);
    short_info.resize(33);
    CHECK(status_of(fb::stream({fb::block(0, short_info)}, a.frames)) == AG4_INVALID_STRUCTURE);
    CHECK(status_of(text_bytes("fLaC")) == AG4_INVALID_STRUCTURE);   // no block at all
    CHECK(status_of(text_bytes("fLaX")) == AG4_UNSUPPORTED_FORMAT);
    CHECK(status_of(fb::stream_of(a)) == 0);
}

TEST_CASE("flac reader: an ID3v2 tag in front of fLaC", "[flac-reader]") {
    const fb::Bytes id3 = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'T', 'i', 't', 'l'}), 0, 3));
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    const fb::Bytes f = cat({id3, fb::stream_of(a, {fb::vorbis_comment("v", {"TITLE=V"})})});
    const FileModel m = read(f);
    REQUIRE(m.tags.size() == 2);
    CHECK(m.tags[0].type == TagType::Id3v2_3);
    CHECK(m.tags[0].position == ag4::TagPosition::Start);
    CHECK(m.tags[1].type == TagType::VorbisComment);
    CHECK(names(m.layout) == std::vector<std::string>{"id3v2", "fLaC", "STREAMINFO", "VORBIS_COMMENT", "audio"});
    CHECK(m.layout.children[1].range.offset == id3.size());
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].offset == f.size() - a.frames.size());
    CHECK(m.audio.samples == 8192);
    const ag4::AudioRanges r = exact(f, m);
    REQUIRE(r.ranges.size() == 1);
    CHECK(r.ranges[0].end() == f.size());
}

// ---- the exact audio ranges (Decision 5)

TEST_CASE("flac reader: the exact end of a clean stream is the end of the file", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 10000, 4096));
    const fb::Bytes f = fb::stream_of(a);
    const FileModel m = read(f);
    const ag4::AudioRanges r = exact(f, m);
    REQUIRE(r.ranges.size() == 1);
    CHECK(r.ranges[0].offset == kHead);
    CHECK(r.ranges[0].end() == f.size());
    CHECK(r.limit == f.size());
}

TEST_CASE("flac reader: the exact end lies in front of bytes behind the last frame", "[flac-reader]") {
    // 100 zero bytes and 100 other bytes behind the last frame
    const auto check_end = [](const fb::Audio& a) {
        for (const std::byte filler : {std::byte{0}, std::byte{0x55}}) {
            CAPTURE(std::to_integer<int>(filler));
            fb::Bytes f = fb::stream_of(a);
            const uint64_t end = f.size();
            f.resize(f.size() + 100, filler);
            const FileModel m = read(f);
            REQUIRE(m.audio_ranges.ranges.size() == 1);
            CHECK(m.audio_ranges.ranges[0].end() == f.size());   // the analysis does not know where the frames end
            const ag4::AudioRanges r = exact(f, m);
            REQUIRE(r.ranges.size() == 1);
            CHECK(r.ranges[0].offset == kHead);
            CHECK(r.ranges[0].end() == end);
        }
    };
    SECTION("frames of one size") { check_end(fb::audio(spec_of(44100, 2, 16, 4096 * 3, 4096))); }
    SECTION("the last frame is the longest; its running CRC-16 is 0 by chance inside it") {
        fb::StreamSpec s = spec_of(44100, 2, 16);
        s.block_sizes = {16, 4096};
        const fb::Audio a = fb::audio(s);
        // the chance candidate the first-candidate rule fell for (533 bytes in front of the end): proven with the builder's bitwise CRC
        const fb::Bytes f = fb::stream_of(a);
        const size_t last = kHead + a.frame_offsets[1];
        REQUIRE(fb::crc16(f, last, f.size() - 533) == 0);
        check_end(a);
    }
    SECTION("STREAMINFO without frame sizes") {
        fb::Audio a = fb::audio(spec_of(44100, 2, 16, 4096 * 2 + 100, 4096));
        a.info.min_frame = 0;
        a.info.max_frame = 0;
        check_end(a);
    }
    SECTION("total samples unknown") {
        fb::StreamSpec s = spec_of(44100, 1, 8, 1000, 100);
        s.streaminfo_total = false;
        check_end(fb::audio(s));
    }
    SECTION("FIXED subframes, mid-side, escaped partitions") {
        fb::StreamSpec s = spec_of(44100, 2, 16, 4096 * 2 + 100, 4096);
        s.kind = fb::FrameSpec::Fixed;
        s.order = 2;
        s.stereo_code = 10;
        s.partition_order = 2;
        s.rice = {fb::kRiceEscape, 5};
        check_end(fb::audio(s));
    }
    SECTION("LPC subframes, variable block size, wasted bits") {
        fb::StreamSpec s = spec_of(48000, 2, 24);
        s.kind = fb::FrameSpec::Lpc;
        s.order = 3;
        s.lpc_precision = 6;
        s.lpc_shift = 2;
        s.lpc_coefficients = {8, -4, 0};
        s.partition_order = 3;
        s.wasted = {1, 2};
        s.block_sizes = {16, 4096, 1000};
        check_end(fb::audio(s));
    }
}

TEST_CASE("flac reader: a last frame whose CRC-16 ends in 0x00 ends at the end of the file", "[flac-reader]") {
    // the register of the CRC-16 is 0 one byte before the end of such a frame: a rule from the CRC alone would end the audio there
    fb::Audio a;
    for (uint64_t total = 65; total < 65 + 4000; ++total) {
        a = fb::audio(spec_of(44100, 1, 8, total, 64));
        if (a.frames.back() == std::byte{0}) break;
    }
    REQUIRE(a.frames.back() == std::byte{0});
    const fb::Bytes f = fb::stream_of(a);
    const FileModel m = read(f);
    const ag4::AudioRanges r = exact(f, m);
    REQUIRE(r.ranges.size() == 1);
    CHECK(r.ranges[0].end() == f.size());
}

TEST_CASE("flac reader: a last frame whose CRC-16 fails: the range reaches up to the limit", "[flac-reader]") {
    // the documented behaviour of compute_flac_audio_ranges: no position behind the last header ends the frame, so nothing better than the
    // limit can be told without decoding
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 4096 * 3, 4096));
    fb::Bytes f = fb::stream_of(a);
    f.back() ^= std::byte{0x5A};
    const FileModel m = read(f);
    CHECK(m.audio.samples == 4096 * 3);
    const ag4::AudioRanges r = exact(f, m);
    REQUIRE(r.ranges.size() == 1);
    CHECK(r.ranges[0].offset == kHead);
    CHECK(r.ranges[0].end() == f.size());
}

TEST_CASE("flac reader: the analysis and the exact ranges read only the head and the tail", "[flac-reader]") {
    fb::StreamSpec s = spec_of(44100, 2, 16, 4096 * 256, 4096);   // 256 frames of about 16 KiB: 4 MiB
    s.streaminfo_total = false;
    const fb::Audio a = fb::audio(s);
    const fb::Bytes f = fb::stream_of(a, {fb::vorbis_comment("v", {"TITLE=T"})});
    REQUIRE(f.size() > 4 * 1000 * 1000);
    const ag4::MemorySource mem(f);
    ag4::CountingSource counting(mem);
    ag4::ReaderOptions o;
    o.source_is_cached = true;   // every read reaches the counting source
    const FileModel m = ag4::read_flac(counting, o);
    check_model(m, f.size());
    CHECK(m.audio.samples == 4096 * 256);
    CHECK(m.audio.samples_exact);
    CHECK(counting.bytes() < 100 * 1024);   // the blocks, the first frame header, one block of 64 KiB at the end, the last 16 KB for the tags
    counting.reset();
    const ag4::AudioRanges r = ag4::compute_flac_audio_ranges(counting, m, o.limits);
    REQUIRE(r.ranges.size() == 1);
    CHECK(r.ranges[0].end() == f.size());
    CHECK(counting.bytes() < 100 * 1024);   // STREAMINFO, the first header, the last block and the last frame
}

TEST_CASE("flac reader: a 4 GiB stream with total samples reads its head and at most the scan limit at its end", "[flac-reader]") {
    // the last frame is looked for to compare it with STREAMINFO (deviation 9): here the end holds zeros, so the backward search gives up
    // after limits.max_scan_without_structure bytes
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 4096, 4096));
    fb::StreamInfo si = a.info;
    si.total_samples = 1ull << 32;
    const fb::Bytes head = fb::stream({fb::streaminfo_block(si)}, a.frames);
    const uint64_t size = (4ull << 30) + 1000;
    const fb::SparseSource sparse(size, {{0, head}});
    const ag4::CountingSource counting(sparse);
    ag4::ReaderOptions o;
    o.source_is_cached = true;
    const FileModel m = read(counting, o);
    CHECK(counting.bytes() < 1024 + o.limits.max_scan_without_structure + 64 * 1024);
    CHECK(m.audio.samples == 1ull << 32);
    CHECK(m.audio.samples_exact);
    CHECK(m.audio.bitrate_average == (size - kHead) * 8 * 44100 / (1ull << 32));
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].offset == kHead);
    CHECK(m.audio_ranges.ranges[0].end() == size);
    CHECK(m.audio_ranges.limit == size);
}

// ---- RFC 9639 appendix D

TEST_CASE("flac reader: RFC 9639 example 1", "[flac-reader]") {
    const fb::Bytes f = from_hex(kExample1);
    REQUIRE(f.size() == 0x39);
    const FileModel m = read(f);
    // D.1: 44.1 kHz, 16 bits, 2 channels, 1 sample, one frame
    CHECK(m.audio.sample_rate == 44100);
    CHECK(m.audio.channels == 2);
    CHECK(m.audio.bits_per_sample == 16);
    CHECK(m.audio.samples == 1);
    CHECK(m.audio.speaker_mask == 0x3);
    CHECK(m.audio_ranges.ranges[0].offset == 0x2A);
    CHECK(warnings(m) == 0);
    CHECK(exact(f, m).ranges[0].end() == 0x39);
}

TEST_CASE("flac reader: RFC 9639 example 2", "[flac-reader]") {
    const fb::Bytes f = from_hex(kExample2);
    REQUIRE(f.size() == 0xE3);
    const FileModel m = read(f);
    // D.2: 19 samples, 44.1 kHz, 16 bits, stereo; a seek table with one point, a Vorbis comment with a Hebrew title, 6 bytes of padding
    CHECK(m.audio.samples == 19);
    CHECK(m.audio.sample_rate == 44100);
    CHECK(m.audio.channels == 2);
    CHECK(m.audio.bits_per_sample == 16);
    CHECK(names(m.layout) == std::vector<std::string>{"fLaC", "STREAMINFO", "SEEKTABLE", "VORBIS_COMMENT", "PADDING", "audio"});
    REQUIRE(m.tags.size() == 1);
    CHECK(m.tags[0].items[0].texts == std::vector<std::string>{"reference libFLAC 1.3.3 20190804"});
    CHECK(m.tags[0].items[1].key == "TITLE");
    CHECK(m.tags[0].items[1].texts == std::vector<std::string>{"\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D"});
    CHECK(m.audio_ranges.ranges[0].offset == 0x88);
    CHECK(warnings(m) == 0);
    CHECK(exact(f, m).ranges[0].end() == 0xE3);
}

TEST_CASE("flac reader: RFC 9639 example 3", "[flac-reader]") {
    const fb::Bytes f = from_hex(kExample3);
    REQUIRE(f.size() == 0x49);
    const FileModel m = read(f);
    // D.3: 32 kHz, 8 bits, mono, 24 samples
    CHECK(m.audio.sample_rate == 32000);
    CHECK(m.audio.channels == 1);
    CHECK(m.audio.bits_per_sample == 8);
    CHECK(m.audio.samples == 24);
    CHECK(m.audio.mode == ChannelMode::Mono);
    CHECK(m.audio.speaker_mask == 0x4);
    CHECK(warnings(m) == 0);
    CHECK(exact(f, m).ranges[0].end() == 0x49);
}

// ---- deviation 9 (owner, 2026-10-11): frames that change sample rate, channels or bit depth

namespace {

struct FrameProps {
    unsigned channels;
    uint32_t rate = 44100;
    unsigned bits = 16;
    uint32_t block = 64;
};

// A fixed block size stream whose frames have these properties (frame numbers 0, 1, ...; VERBATIM subframes, independent channels), behind
// STREAMINFO `si` (its block sizes are set to 64).
fb::Bytes changing_stream(fb::StreamInfo si, const std::vector<FrameProps>& frames) {
    si.min_block = si.max_block = 64;
    fb::Bytes audio;
    uint64_t number = 0;
    for (const FrameProps& f : frames) {
        fb::FrameSpec spec;
        spec.number = number++;
        spec.block_size = f.block;
        spec.rate = f.rate;
        spec.channels_code = f.channels - 1;
        spec.bits = f.bits;
        spec.samples = fb::pcm_samples(f.channels, f.block, f.bits);
        fb::detail::append(audio, fb::frame(spec));
    }
    return fb::stream({fb::streaminfo_block(si)}, audio);
}

fb::StreamInfo info_of(unsigned channels, uint64_t total, uint32_t rate = 44100, unsigned bits = 16) {
    fb::StreamInfo si;
    si.rate = rate;
    si.channels = channels;
    si.bits = bits;
    si.total_samples = total;
    return si;
}

size_t count_of(const FileModel& m, std::string_view text) {
    size_t n = 0;
    for (const ag4::Diagnostic& d : m.diagnostics.entries())
        if (d.text.find(text) != std::string::npos) ++n;
    return n;
}

constexpr std::string_view kChange = "the audio properties change in the stream";

}  // namespace

TEST_CASE("flac reader: increasing channels with total samples 0 (FLAC_Increasing_Number_Of_Channels)", "[flac-reader]") {
    std::vector<FrameProps> frames;
    for (unsigned ch = 1; ch <= 8; ++ch) frames.push_back({ch});
    const fb::Bytes f = changing_stream(info_of(1, 0), frames);
    const FileModel m = read(f);
    CHECK(m.audio.channels == 1);       // STREAMINFO's
    CHECK(m.audio.samples == 8 * 64);   // the last frame: number 7 x 64 + 64
    CHECK(m.audio.samples_exact);       // the rate does not change
    CHECK(count_of(m, kChange) == 1);
    CHECK(has(m, Severity::Warning, "the last frame has 8 channels"));
    CHECK_FALSE(has(m, Severity::Warning, "the first frame has"));
    CHECK(exact(f, m).ranges[0].end() == f.size());   // the last frame's own 8 channels are walked
}

TEST_CASE("flac reader: decreasing channels with total samples 0", "[flac-reader]") {
    std::vector<FrameProps> frames;
    for (unsigned ch = 8; ch >= 1; --ch) frames.push_back({ch});
    const fb::Bytes f = changing_stream(info_of(8, 0), frames);
    const FileModel m = read(f);
    CHECK(m.audio.channels == 8);
    CHECK(m.audio.speaker_mask == 0x63F);
    CHECK(m.audio.samples == 8 * 64);
    CHECK(m.audio.samples_exact);
    CHECK(count_of(m, kChange) == 1);
    CHECK(has(m, Severity::Warning, "the last frame has 1 channel"));
    CHECK(exact(f, m).ranges[0].end() == f.size());
}

TEST_CASE("flac reader: STREAMINFO says 5 channels, the frames have 1 (FLAC_Wrong_Number_of_Channels)", "[flac-reader]") {
    for (const uint64_t total : {uint64_t{0}, uint64_t{3 * 64}}) {
        CAPTURE(total);
        const fb::Bytes f = changing_stream(info_of(5, total), {{1}, {1}, {1}});
        const FileModel m = read(f);
        CHECK(m.audio.channels == 5);
        CHECK(m.audio.samples == 3 * 64);
        CHECK(m.audio.samples_exact);
        CHECK(count_of(m, kChange) == 1);
        CHECK(has(m, Severity::Warning, "the first frame has 1 channel; the last frame has 1 channel"));
        CHECK(exact(f, m).ranges[0].end() == f.size());
    }
}

TEST_CASE("flac reader: a changing sample rate makes the duration inexact", "[flac-reader]") {
    SECTION("the last frame") {
        const fb::Bytes f = changing_stream(info_of(2, 3 * 64), {{2}, {2}, {2, 48000}});
        const FileModel m = read(f);
        CHECK(m.audio.sample_rate == 44100);
        CHECK(m.audio.samples == 3 * 64);
        CHECK_FALSE(m.audio.samples_exact);
        CHECK(has(m, Severity::Warning, "the last frame has 48000 Hz"));
        CHECK(exact(f, m).ranges[0].end() == f.size());
    }
    SECTION("the first frame, total samples 0") {
        const fb::Bytes f = changing_stream(info_of(2, 0), {{2, 8000}, {2}, {2}});
        const FileModel m = read(f);
        CHECK(m.audio.sample_rate == 44100);
        CHECK(m.audio.samples == 3 * 64);
        CHECK_FALSE(m.audio.samples_exact);
        CHECK(has(m, Severity::Warning, "the first frame has 8000 Hz"));
        CHECK(count_of(m, kChange) == 1);
    }
    SECTION("only in the middle: not seen (no walk over every frame)") {
        const fb::Bytes f = changing_stream(info_of(2, 3 * 64), {{2}, {2, 8000}, {2}});
        const FileModel m = read(f);
        CHECK(m.audio.samples_exact);
        CHECK(count_of(m, kChange) == 0);
    }
}

TEST_CASE("flac reader: a changing bit depth (uncommon/04)", "[flac-reader]") {
    const fb::Bytes f = changing_stream(info_of(2, 0), {{2, 44100, 16}, {2, 44100, 24}, {2, 44100, 8}});
    const FileModel m = read(f);
    CHECK(m.audio.bits_per_sample == 16);
    CHECK(m.audio.samples == 3 * 64);
    CHECK(m.audio.samples_exact);   // samples count the same at every depth
    CHECK(has(m, Severity::Warning, "the last frame has 8 bits"));
    CHECK(count_of(m, kChange) == 1);
    CHECK(exact(f, m).ranges[0].end() == f.size());   // the last frame's 8 bits, not STREAMINFO's 16
}

TEST_CASE("flac reader: frames that agree with STREAMINFO give no warning", "[flac-reader]") {
    const fb::Bytes f = changing_stream(info_of(3, 0, 48000, 24), {{3, 48000, 24}, {3, 48000, 24}});
    const FileModel m = read(f);
    CHECK(warnings(m) == 0);
    CHECK(m.audio.samples_exact);
    // header codes that refer to STREAMINFO (sample rate 0b0000, bit depth 0b000) agree by definition
    fb::StreamSpec s = spec_of(44100, 2, 16, 3 * 64, 64);
    s.rate_code = 0;
    s.bits_code = 0;
    s.streaminfo_total = false;
    const FileModel deferred = read(fb::stream_of(fb::audio(s)));
    CHECK(warnings(deferred) == 0);
    CHECK(deferred.audio.samples == 3 * 64);
}

// ---- deviation 1 (owner, 2026-10-11): tags around the stream

namespace {

fb::Bytes id3v1_tag(std::string_view title) {
    fb::Bytes b(128, std::byte{0});
    std::memcpy(b.data(), "TAG", 3);
    std::memcpy(b.data() + 3, title.data(), title.size());
    b[127] = std::byte{255};
    return b;
}

// Lyrics3 v2 with one field IND ("00"): "LYRICSBEGIN", the fields, the size of both in six digits, "LYRICS200".
fb::Bytes lyrics3v2_tag() {
    const std::string body = "LYRICSBEGININD0000200";
    return text_bytes(body + "0000" + std::to_string(body.size()) + "LYRICS200");
}

// An APEv2 tag with header and footer and one item Title = `title`.
fb::Bytes ape_tag(std::string_view title) {
    fb::Bytes item;
    const uint32_t n = static_cast<uint32_t>(title.size());
    for (int i = 0; i < 4; ++i) item.push_back(static_cast<std::byte>((n >> (8 * i)) & 0xFF));
    for (int i = 0; i < 4; ++i) item.push_back(std::byte{0});
    fb::detail::append(item, text_bytes("Title"));
    item.push_back(std::byte{0});
    fb::detail::append(item, text_bytes(title));
    auto block = [&](bool header) {
        fb::Bytes b = text_bytes("APETAGEX");
        const uint32_t fields[4] = {2000, static_cast<uint32_t>(item.size() + 32), 1, 0x80000000u | (header ? 0x20000000u : 0u)};
        for (uint32_t v : fields)
            for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
        b.resize(32, std::byte{0});
        return b;
    };
    return cat({block(true), item, block(false)});
}

std::string title_of(const FileModel& m) {
    const std::vector<std::string> v = ag4::field_values(m, ag4::Field::Title);
    return v.empty() ? std::string() : v.front();
}

}  // namespace

TEST_CASE("flac reader: an ID3v1 tag behind the last frame", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 4096 * 2 + 100, 4096));
    const fb::Bytes stream = fb::stream_of(a);
    const fb::Bytes f = cat({stream, id3v1_tag("Behind")});
    const FileModel m = read(f);
    REQUIRE(m.tags.size() == 1);
    CHECK(m.tags[0].type == TagType::Id3v1);
    CHECK(m.tags[0].position == ag4::TagPosition::End);
    CHECK(m.tags[0].range.offset == stream.size());
    CHECK(title_of(m) == "Behind");
    CHECK(names(m.layout) == std::vector<std::string>{"fLaC", "STREAMINFO", "audio", "id3v1"});
    CHECK(child(m.layout, "audio")->range.end() == stream.size());
    // the audio region and its limit end where the tag starts
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].end() == stream.size());
    CHECK(m.audio_ranges.limit == stream.size());
    CHECK(m.audio.bitrate_average == uint64_t{a.frames.size()} * 8 * 44100 / (4096 * 2 + 100));
    const ag4::Diagnostic* note = find(m, "RFC 9639 has no place for a tag behind the last frame");
    REQUIRE(note != nullptr);
    CHECK(note->severity == Severity::Info);
    CHECK(note->position == stream.size());
    CHECK(warnings(m) == 0);
    const ag4::AudioRanges r = exact(f, m);
    REQUIRE(r.ranges.size() == 1);
    CHECK(r.ranges[0].end() == stream.size());
    CHECK(r.limit == stream.size());
}

TEST_CASE("flac reader: APE, Lyrics3 v2 and ID3v1 behind bytes that are no tag", "[flac-reader]") {
    fb::StreamSpec s = spec_of(44100, 1, 8, 1000, 100);
    s.streaminfo_total = false;   // the last frame is searched in front of the tags
    const fb::Audio a = fb::audio(s);
    const fb::Bytes stream = fb::stream_of(a);
    const fb::Bytes junk(77, std::byte{0x55});
    const fb::Bytes ape = ape_tag("From APE");
    const fb::Bytes f = cat({stream, junk, ape, lyrics3v2_tag(), id3v1_tag("From ID3v1")});
    const FileModel m = read(f);
    REQUIRE(m.tags.size() == 3);
    CHECK(m.tags[0].type == TagType::Ape2);
    CHECK(m.tags[0].range.offset == stream.size() + 77);
    CHECK(m.tags[1].type == TagType::Lyrics3v2);
    CHECK(m.tags[2].type == TagType::Id3v1);
    CHECK(title_of(m) == "From APE");   // APE before ID3v1
    CHECK(names(m.layout) == std::vector<std::string>{"fLaC", "STREAMINFO", "audio", "ape", "lyrics3v2", "id3v1"});
    CHECK(m.audio_ranges.limit == stream.size() + 77);   // the junk belongs to the audio region until the exact end is known
    CHECK(m.audio.samples == 1000);
    CHECK(m.audio.samples_exact);
    CHECK(count_of(m, "RFC 9639 has no place") == 3);
    const ag4::AudioRanges r = exact(f, m);
    REQUIRE(r.ranges.size() == 1);
    CHECK(r.ranges[0].end() == stream.size());   // the exact end in front of the junk
}

TEST_CASE("flac reader: the field priority Vorbis comment, ID3v2, APE, ID3v1 with tags around the stream", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    const fb::Bytes id3 = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'I', 'd', '3'}), 0, 3));
    const auto with = [&](const std::vector<std::string>& vorbis, bool v2, bool ape_tagged) {
        const fb::Bytes stream = vorbis.empty() ? fb::stream_of(a) : fb::stream_of(a, {fb::vorbis_comment("v", vorbis)});
        return title_of(read(cat({v2 ? id3 : fb::Bytes{}, stream, ape_tagged ? ape_tag("Ape") : fb::Bytes{}, id3v1_tag("V1")})));
    };
    CHECK(with({"TITLE=Vorbis"}, true, true) == "Vorbis");
    CHECK(with({"ARTIST=x"}, true, true) == "Id3");
    CHECK(with({}, false, true) == "Ape");
    CHECK(with({}, false, false) == "V1");
}

TEST_CASE("flac reader: the leading ID3v2 tag gets the note too", "[flac-reader]") {
    const fb::Bytes id3 = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'T'}), 0, 3));
    const FileModel m = read(cat({id3, fb::stream_of(fb::audio(spec_of(44100, 2, 16, 8192, 4096)))}));
    const ag4::Diagnostic* note = find(m, "RFC 9639 has no place for a tag in front of fLaC");
    REQUIRE(note != nullptr);
    CHECK(note->severity == Severity::Info);
    CHECK(note->position == 0);
    CHECK(warnings(m) == 0);
}

TEST_CASE("flac reader: a stream without tags around it gets no note", "[flac-reader]") {
    const FileModel m = read(fb::stream_of(fb::audio(spec_of(44100, 2, 16, 8192, 4096))));
    CHECK(count_of(m, "RFC 9639 has no place") == 0);
}

TEST_CASE("flac reader: trailing tags count against max_tags_per_file", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    const fb::Bytes f = cat({fb::stream_of(a, {fb::vorbis_comment("v", {"TITLE=T"})}), ape_tag("B"), id3v1_tag("C")});
    ag4::ReaderOptions o;
    o.limits.max_tags_per_file = 3;
    CHECK(status_of(f, o) == 0);
    o.limits.max_tags_per_file = 2;
    CHECK(status_of(f, o) == AG4_LIMIT_EXCEEDED);
}

// ---- deviations 2a and 4 through the reader

TEST_CASE("flac reader: the text fallback of the options reaches the Vorbis comment", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    const fb::Bytes f = fb::stream_of(a, {fb::vorbis_comment("v", {"TITLE=\x80"})});
    CHECK(title_of(read(f)) == "\xE2\x82\xAC");   // Windows-1252 by default
    ag4::ReaderOptions o;
    o.text_fallback = ag4::TextFallback::Latin1;
    CHECK(title_of(read(f, o)) == "\xC2\x80");
}

TEST_CASE("flac reader: a METADATA_BLOCK_PICTURE field is a picture of the Vorbis comment", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    const std::string b64 = fb::base64(fb::picture(3, "image/png", "Front", 0, 0, 0, 0, kImage).payload);
    const std::vector<fb::Block> extra{fb::vorbis_comment("v", {"TITLE=T", "METADATA_BLOCK_PICTURE=" + b64}),
                                       fb::picture(4, "image/png", "", 0, 0, 0, 0, kImage)};
    const FileModel m = read(fb::stream_of(a, extra));   // check_model: tags_consistent holds for the base64 picture
    REQUIRE(m.tags.size() == 2);
    REQUIRE(m.pictures.size() == 2);
    CHECK(m.pictures[0].tag_index == 0);   // the Vorbis comment
    CHECK(m.pictures[0].item_index == 2);
    CHECK(m.pictures[0].transform == ag4::kTransformBase64);
    CHECK(m.pictures[0].size == kImage.size());
    CHECK(m.pictures[0].item_id == m.tags[0].items[2].id);
    CHECK(m.pictures[1].tag_index == 1);   // the PICTURE block
    CHECK(has(m, Severity::Info, "a picture as base64"));
    CHECK(warnings(m) == 0);
    const LayoutNode* vc = child(m.layout, "VORBIS_COMMENT");
    REQUIRE(vc != nullptr);
    CHECK(vc->children[1].children.back().name == "METADATA_BLOCK_PICTURE");
    CHECK(vc->children[1].children.back().state == Understanding::Understood);
}

// ---- MaxMemoryPerHandle (concept 7.1): the estimate of what the reader keeps

namespace {

ag4::ReaderOptions with_memory(uint64_t limit) {
    ag4::ReaderOptions o;
    o.limits.max_memory_per_handle = limit;
    return o;
}

}  // namespace

TEST_CASE("flac reader: many metadata blocks exceed MaxMemoryPerHandle", "[flac-reader]") {
    // 20,000 empty PADDING blocks (80 KB): the blocks of the walk and their layout nodes cost more than 1 MiB (the smallest value the option
    // takes, set explicitly) in either build.  Without the memory budget the reader returned a model.
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    const fb::Bytes f = fb::stream_of(a, std::vector<fb::Block>(20000, fb::padding(0)));
    CHECK(f.size() < 100000 + a.frames.size());
    CHECK(status_of(f, with_memory(1 * ag4::Limits::kMiB)) == AG4_LIMIT_EXCEEDED);
    CHECK(status_of(f, with_memory(64 * ag4::Limits::kMiB)) == 0);
    // a run of 20,000 PICTURE blocks: one tag whose items and layout nodes count, and the blocks the run keeps; max_pictures_per_file raised so
    // that the memory is the limit
    ag4::ReaderOptions o = with_memory(1 * ag4::Limits::kMiB);
    o.limits.max_pictures_per_file = 30000;
    const fb::Bytes p = fb::stream_of(a, std::vector<fb::Block>(20000, fb::picture(3, "image/png", "", 1, 1, 24, 0, kImage)));
    CHECK(status_of(p, o) == AG4_LIMIT_EXCEEDED);
    o.limits.max_memory_per_handle = 64 * ag4::Limits::kMiB;
    CHECK(status_of(p, o) == 0);
}

TEST_CASE("flac reader: normal files stay below MaxMemoryPerHandle of 1 MiB", "[flac-reader]") {
    const fb::Audio a = fb::audio(spec_of(44100, 2, 16, 8192, 4096));
    const std::vector<fb::Block> extra{
        fb::seektable({fb::SeekPoint{0, 0, 4096}, fb::SeekPoint{4096, a.frame_offsets[1], 4096}}),
        fb::vorbis_comment("vendor", {"TITLE=T", "ARTIST=A", "ARTIST=B"}),
        fb::cuesheet("", 0, false, {fb::CueTrack{0, 1, "", false, false, {fb::CueIndex{0, 1}}}, fb::CueTrack{8192, 255, "", false, false, {}}}),
        fb::picture(3, "image/png", "Cover", 1, 2, 24, 0, kImage),
        fb::padding(100)};
    const fb::Bytes f = cat({ib::tag_bytes(4, 0, ib::frame("TIT2", ib::b({3, 'F'}))), fb::stream_of(a, extra)});
    const ag4::ReaderOptions o = with_memory(1 * ag4::Limits::kMiB);
    const FileModel m = read(f, o);
    CHECK(m.tags.size() == 3);
    CHECK(m.pictures.size() == 1);
    const ag4::MemorySource s(f);
    CHECK(ag4::compute_flac_audio_ranges(s, m, o.limits).exact);
}
