// SPDX-License-Identifier: LGPL-2.1-or-later
// The AAC reader (ADTS and ADIF) on the files of the builder (tests/support/aac_builder.hpp, written from docs/formats/aac-sources.md and checked against
// tools/check/aac_reference.py, ffprobe and mutagen) and on hand-made variants.  Every expected value comes from the parameters the builder was given,
// from the builder's report of what it wrote (Expected, the frame offsets and lengths), from the format rules of the digest or from the decisions of the plan
// for M2.6h (Decisions 1 to 5, "Rules proposed from the sources"), never from the reader.  Every model is checked for a consistent layout that
// covers every byte, consistent tags and valid ranges.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/aac.hpp"
#include "formats/aac_reader.hpp"
#include "formats/probe.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "model/tags.hpp"
#include "support/aac_builder.hpp"
#include "support/memory_io.hpp"
#include "tags/fields.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace aacb = testsupport::aacb;
using ag4::ChannelMode;
using ag4::Codec;
using ag4::Container;
using ag4::FileModel;
using ag4::LayoutNode;
using ag4::Severity;
using ag4::TagType;
using ag4::Understanding;

namespace {

void check_model(const FileModel& m, uint64_t size) {
    CHECK(ag4::layout_is_consistent(m.layout, size));
    CHECK(ag4::layout_covered_bytes(m.layout) == size);
    CHECK(ag4::tags_consistent(m, size));
    CHECK(ag4::ranges_valid(m.audio_ranges, size));
}

ag4::ReaderOptions options(bool exact = false) {
    ag4::ReaderOptions o;
    o.exact_frame_scan = exact;
    return o;
}

FileModel read(const aacb::Bytes& b, const ag4::ReaderOptions& o = options()) {
    const ag4::MemorySource s{std::span<const std::byte>(b)};
    FileModel m = ag4::read_aac(s, o);
    check_model(m, b.size());
    return m;
}

int status_of(const aacb::Bytes& b, const ag4::ReaderOptions& o = options()) {
    try {
        read(b, o);
    } catch (const ag4::Failure& e) {
        return e.status();
    }
    return 0;
}

bool has(const FileModel& m, Severity s, std::string_view text) {
    for (const ag4::Diagnostic& d : m.diagnostics.entries())
        if (d.severity == s && d.text.find(text) != std::string::npos) return true;
    return false;
}

size_t count(const FileModel& m, Severity s) {
    size_t n = 0;
    for (const ag4::Diagnostic& d : m.diagnostics.entries())
        if (d.severity == s) ++n;
    return n;
}

using Names = std::vector<std::string>;

Names names(const LayoutNode& n) {
    Names r;
    for (const LayoutNode& c : n.children) r.push_back(c.name);
    return r;
}

const LayoutNode* child(const LayoutNode& n, std::string_view name) {
    for (const LayoutNode& c : n.children)
        if (c.name == name) return &c;
    return nullptr;
}

std::vector<std::string> field(const FileModel& m, ag4::Field f) { return ag4::field_values(m, f); }

aacb::Bytes cat(aacb::Bytes a, const aacb::Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

aacb::Bytes slice(const aacb::Bytes& b, uint64_t from, uint64_t to) {
    return aacb::Bytes(b.begin() + static_cast<std::ptrdiff_t>(from), b.begin() + static_cast<std::ptrdiff_t>(to));
}

// The diagnostic categories of the builder (Expected::diagnostics), recognised from what the reader reported: the path, the severity and the words of the
// decided rule.  Anything else is "other".
std::set<std::string> categories(const FileModel& m) {
    std::set<std::string> r;
    for (const ag4::Diagnostic& d : m.diagnostics.entries()) {
        const bool w = d.severity == Severity::Warning;
        const auto in = [&](std::string_view t) { return d.text.find(t) != std::string::npos; };
        if (d.structure_path == "junk" && w && in("are no tag: they are skipped (junk)")) r.insert("junk");
        else if (d.structure_path == "frame" && !w && in("raw data blocks in the first frame: the program config element is not read")) r.insert("pce_multi_block");
        else if (d.structure_path == "frame" && !w && in("does not start with a program config element")) r.insert("pce_missing");
        else if (d.structure_path == "frame" && !w && in("program config element of the first raw data block is cut")) r.insert("pce_truncated");
        else if (d.structure_path == "header" && !w && in("bit rate of the ADIF header is 0 (unknown)")) r.insert("adif_bitrate_zero");
        else if (d.structure_path == "id3v2" && !w && in("an ID3v2 tag of")) r.insert("id3v2_inside");
        else if (d.structure_path == "frame" && w && in("has another fixed header")) r.insert("fixed_header_change");
        else if (d.structure_path == "audio" && w && in("belong to no frame")) r.insert("damaged");
        else if (d.structure_path == "audio" && w && in("too few for a frame header")) r.insert("damaged");
        else if (d.structure_path == "frame" && w && in("runs past the end of the audio")) r.insert("cut_frame");
        else r.insert("other: " + d.structure_path + ": " + d.text);
    }
    return r;
}

// The categories of the walk (exact mode only).
const std::set<std::string> kWalkCategories = {"id3v2_inside", "fixed_header_change", "damaged", "cut_frame"};

std::string layout_name(const aacb::TagInfo& t) {
    if (t.kind == "lyrics3") return t.version == 2 ? "lyrics3v2" : "lyrics3v1";
    return t.kind;
}

TagType tag_type(const aacb::TagInfo& t) {
    if (t.kind == "id3v2") return t.version == 2 ? TagType::Id3v2_2 : (t.version == 3 ? TagType::Id3v2_3 : TagType::Id3v2_4);
    if (t.kind == "ape") return t.version == 1000 ? TagType::Ape1 : TagType::Ape2;
    if (t.kind == "id3v1") return TagType::Id3v1;
    return t.version == 2 ? TagType::Lyrics3v2 : TagType::Lyrics3v1;
}

// The estimate of the plan's Decision 1 from the builder's frames: the frames that follow each other from the first one (at most 100), their blocks (the low
// two bits of the seventh header byte + 1, read here by hand) and bytes, and the size of the audio range: floor(size * blocks * 1024 / bytes).
uint64_t expected_estimate(const aacb::Built& b, std::optional<uint64_t> audio_end = std::nullopt) {
    const aacb::Expected& e = b.e;
    uint64_t bytes = 0, blocks = 0;
    uint64_t next = e.first_frame;
    for (size_t i = 0; i < b.frame_offsets.size() && i < 100; ++i) {
        if (b.frame_offsets[i] != next) break;
        bytes += b.frame_lengths[i];
        blocks += (static_cast<unsigned>(b.bytes[static_cast<size_t>(b.frame_offsets[i] + 6)]) & 3u) + 1u;
        next = b.frame_offsets[i] + b.frame_lengths[i];
    }
    if (bytes == 0) return 0;
    const uint64_t size = audio_end.value_or(e.audio_end) - e.first_frame;
    return size * blocks * 1024 / bytes;   // small numbers: no overflow
}

// ag4_open through custom I/O over the bytes
struct Opened {
    testsupport::MemoryStream stream;
    ag4_io io{};
    ag4_file* file = nullptr;
    ag4_status status = AG4_OK;
    explicit Opened(const aacb::Bytes& data, bool exact = false, const char* extension = "aac") {
        stream.data = data;
        io = testsupport::memory_io(stream, extension);
        ag4_config* config = nullptr;
        if (exact) {
            REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
            REQUIRE(ag4_config_set_int(config, AG4_OPT_EXACT_FRAME_SCAN, 1, nullptr) == AG4_OK);
        }
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.io = &io;
        o.config = config;
        status = ag4_open(nullptr, &o, &file, nullptr);
        ag4_config_free(config);
    }
    ~Opened() { ag4_close(file); }
    Opened(const Opened&) = delete;
    Opened& operator=(const Opened&) = delete;
};

// What the model of an example file must say, in the default mode (the estimate) or the exact mode (the walk).
void check_example(const std::string& name, const aacb::Params& p, bool exact) {
    CAPTURE(name, exact);
    const aacb::Built b = aacb::build(p);
    aacb::Expected e = b.e;
    // An ID3v1 tag in front of an APE tag at the end is no tag (M2.6e; owner's decision D3 of M2.6h): the builder and the reference say
    // the same now, its 128 bytes belong to the audio range and the walk finds them to be no frame.
    if (name == "id3v1_then_ape_back") {
        REQUIRE(e.tags_back.size() == 1);
        REQUIRE(e.tags_back[0].kind == "ape");
        REQUIRE(e.audio_end == e.tags_back[0].offset);
        REQUIRE(std::memcmp(b.bytes.data() + e.audio_end - 128, "TAG", 3) == 0);   // the ID3v1 bytes are inside the audio range
        CHECK(std::count(e.diagnostics.begin(), e.diagnostics.end(), std::string("damaged")) == 1);
    }
    const FileModel m = read(b.bytes, options(exact));
    const bool adif = e.container == "adif";

    CHECK(m.format.container == (adif ? Container::AacAdif : Container::AacAdts));
    CHECK(m.format.codec == Codec::Aac);
    CHECK(m.format.raw_codec_id == 0);
    CHECK(m.format.version == (e.mpeg_version == "MPEG-2" ? 20u : 40u));
    CHECK(m.format.profile == e.profile);
    CHECK(m.format.layer == 0);
    CHECK(m.format.confidence == 100);

    const ag4::AudioProperties& a = m.audio;
    CHECK(a.sample_rate == e.sample_rate);
    CHECK(a.channels == e.channels);
    CHECK(a.mode == (e.channels == 1 ? ChannelMode::Mono : e.channels == 2 ? ChannelMode::Stereo : e.channels > 2 ? ChannelMode::Multichannel : ChannelMode::Unknown));
    CHECK(a.bits_per_sample == 0);
    CHECK(a.vbr == e.vbr);
    CHECK(a.speaker_mask == 0);
    CHECK(a.encoder_delay == 0);
    CHECK(a.encoder_padding == 0);
    const uint64_t range = e.audio_end - e.first_frame;
    if (adif) {
        // Decision 2: (bytes behind the header) * 8 / bit rate seconds, never exact; 0 = unknown
        CHECK(!a.samples_exact);
        CHECK(e.body_size == e.audio_end - e.first_frame - e.adif_header_size);
        CHECK(a.samples == (e.adif_bit_rate == 0 ? 0u : e.body_size * 8 * e.sample_rate / e.adif_bit_rate));
        CHECK(a.bitrate_nominal == e.adif_bit_rate);
        CHECK(a.bitrate_average == e.adif_bit_rate);
    } else if (exact) {
        CHECK(a.samples_exact);
        CHECK(a.samples == e.samples);
        uint64_t frame_bytes = 0;
        for (const uint64_t l : b.frame_lengths) frame_bytes += l;
        CHECK(a.bitrate_nominal == (e.samples ? frame_bytes * 8 * e.sample_rate / e.samples : 0u));
        CHECK(a.bitrate_average == (e.samples ? range * 8 * e.sample_rate / e.samples : 0u));
    } else {
        CHECK(!a.samples_exact);
        CHECK(a.samples == expected_estimate(b, e.audio_end));
        CHECK(a.bitrate_average == (a.samples ? range * 8 * e.sample_rate / a.samples : 0u));
    }

    // the audio range of concept 8: from the first frame (or the ADIF magic) to the tags at the end, exact
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.exact);
    CHECK(!m.audio_ranges.in_sample_order);
    CHECK(m.audio_ranges.ranges[0].offset == e.first_frame);
    CHECK(m.audio_ranges.ranges[0].end() == e.audio_end);
    CHECK(m.audio_ranges.limit == e.audio_end);

    // the tags: those in front and behind, never those inside the stream (Decision 3)
    std::vector<aacb::TagInfo> tags = e.tags_front;
    tags.insert(tags.end(), e.tags_back.begin(), e.tags_back.end());
    REQUIRE(m.tags.size() == tags.size());
    for (size_t i = 0; i < tags.size(); ++i) {
        CAPTURE(i);
        CHECK(m.tags[i].type == tag_type(tags[i]));
        CHECK(m.tags[i].range.offset == tags[i].offset);
        CHECK(m.tags[i].range.length == tags[i].size);
        CHECK(m.tags[i].position == (i < e.tags_front.size() ? ag4::TagPosition::Start : ag4::TagPosition::End));
        CHECK(!m.tags[i].damaged);
    }
    bool titled = false;   // every builder tag but Lyrics3v1 has the title "Synthetic" (Lyrics3v2: ETT of 'x')
    for (const aacb::TagInfo& t : tags) titled = titled || t.kind != "lyrics3";
    CHECK(field(m, ag4::Field::Title) == (titled ? std::vector<std::string>{"Synthetic"} : std::vector<std::string>{}));

    // the diagnostics: exactly the builder's categories (the walk's in the exact mode only)
    std::set<std::string> expect;
    for (const std::string& d : e.diagnostics)
        if (exact || !kWalkCategories.count(d)) expect.insert(d);
    CHECK(categories(m) == expect);

    // the layout: the tags in front, junk, the audio, the tags behind
    Names top;
    for (const aacb::TagInfo& t : e.tags_front) top.push_back(layout_name(t));
    const uint64_t tags_end = e.tags_front.empty() ? 0 : e.tags_front.back().offset + e.tags_front.back().size;
    if (e.first_frame > tags_end) top.push_back("junk");
    top.push_back("audio");
    for (const aacb::TagInfo& t : e.tags_back) top.push_back(layout_name(t));
    CHECK(names(m.layout) == top);
    if (e.first_frame > tags_end) {
        const LayoutNode* j = child(m.layout, "junk");
        REQUIRE(j != nullptr);
        CHECK(j->range.offset == tags_end);
        CHECK(j->range.end() == e.first_frame);
        CHECK(j->state == Understanding::Opaque);
    }
    const LayoutNode* au = child(m.layout, "audio");
    REQUIRE(au != nullptr);
    CHECK(au->range.offset == e.first_frame);
    CHECK(au->range.end() == e.audio_end);
    if (adif) {
        CHECK(au->state == Understanding::Understood);
        REQUIRE(au->children.size() == (e.body_size ? 2u : 1u));
        CHECK(au->children[0].name == "header");
        CHECK(au->children[0].range.length == e.adif_header_size);
        if (e.body_size) {
            CHECK(au->children[1].name == "raw data blocks");
            CHECK(au->children[1].state == Understanding::Opaque);
        }
    } else if (!exact) {
        CHECK(au->state == Understanding::Opaque);
        CHECK(au->children.empty());
    } else {
        CHECK(au->state == Understanding::Understood);
        // every frame of the stream lies in a "frames" child; every ID3v2 tag inside is an "id3v2" child; the rest is damaged
        for (size_t i = 0; i < b.frame_offsets.size(); ++i) {
            bool in = false;
            for (const LayoutNode& c : au->children)
                if (c.name == "frames" && c.range.offset <= b.frame_offsets[i] && b.frame_offsets[i] + b.frame_lengths[i] <= c.range.end()) in = true;
            CHECK(in);
        }
        size_t id3 = 0;
        uint64_t frame_bytes = 0, damaged = 0;
        // a frame cut by the end of the audio is the last child "cut frame"
        const bool cut = std::find(e.diagnostics.begin(), e.diagnostics.end(), "cut_frame") != e.diagnostics.end();
        REQUIRE(!au->children.empty());
        CHECK((au->children.back().name == "cut frame") == cut);
        if (cut) CHECK(au->children.back().range.end() == e.audio_end);
        for (const LayoutNode& c : au->children) {
            if (c.name == "id3v2") {
                REQUIRE(id3 < e.id3v2_inside.size());
                CHECK(c.range.offset == e.id3v2_inside[id3].offset);
                CHECK(c.range.length == e.id3v2_inside[id3].size);
                CHECK(c.state == Understanding::Opaque);
                ++id3;
            } else if (c.name == "frames") {
                CHECK(c.state == Understanding::Understood);
                frame_bytes += c.range.length;
            } else {
                CHECK((c.name == "damaged" || c.name == "cut frame"));
                CHECK(c.state == Understanding::Damaged);
                damaged += c.range.length;
            }
        }
        CHECK(id3 == e.id3v2_inside.size());
        uint64_t stream_bytes = 0;
        for (const uint64_t l : b.frame_lengths) stream_bytes += l;
        CHECK(frame_bytes == stream_bytes);
        CHECK((damaged > 0) == (e.diagnostics.end() != std::find_if(e.diagnostics.begin(), e.diagnostics.end(), [](const std::string& d) {
                                   return d == "damaged" || d == "cut_frame";
                               })));
    }
}

const aacb::Bytes kId3 = aacb::build_tag(aacb::TagSpec::id3v2(3));

aacb::Params stream_of(unsigned frames) {
    aacb::Params p;
    p.streams[0].frames = frames;
    return p;
}

}  // namespace

TEST_CASE("aac reader: every example file of the builder, without and with the walk", "[aac-reader]") {
    size_t n = 0;
    aacb::for_each_example([&](const std::string& name, const aacb::Params& p) {
        check_example(name, p, false);
        check_example(name, p, true);
        ++n;
    });
    CHECK(n == 95);
}

TEST_CASE("aac reader: the estimate of the duration and the walk (Decision 1)", "[aac-reader]") {
    SECTION("more than 100 frames of varying length: the estimate is the size over the first 100, the walk counts every frame") {
        aacb::Params p = stream_of(400);
        p.streams[0].block_bytes = {50, 300, 120, 80, 700, 10};
        p.streams[0].blocks = {1, 1, 2, 1, 3};
        const aacb::Built b = aacb::build(p);
        const FileModel est = read(b.bytes);
        const FileModel ex = read(b.bytes, options(true));
        CHECK(ex.audio.samples == b.e.samples);
        CHECK(ex.audio.samples_exact);
        CHECK(!est.audio.samples_exact);
        CHECK(est.audio.samples == expected_estimate(b));
        CHECK(est.audio.samples != ex.audio.samples);   // not the count: the frames behind the first 100 differ
        // the nominal bit rate of the estimate: the 100 frames
        uint64_t bytes = 0, blocks = 0;
        for (size_t i = 0; i < 100; ++i) {
            bytes += b.frame_lengths[i];
            blocks += (static_cast<unsigned>(b.bytes[static_cast<size_t>(b.frame_offsets[i] + 6)]) & 3u) + 1u;
        }
        CHECK(est.audio.bitrate_nominal == bytes * 8 * 44100 / (blocks * 1024));
        CHECK(est.diagnostics.entries().empty());
        CHECK(ex.diagnostics.entries().empty());
    }
    SECTION("a variable rate frame behind the first 100: only the walk sees it") {
        aacb::Params p = stream_of(150);
        p.streams[0].vbr_only_frame = 120;
        const aacb::Bytes f = aacb::build(p).bytes;
        CHECK(!read(f).audio.vbr);
        CHECK(read(f, options(true)).audio.vbr);
        p.streams[0].vbr_only_frame = 99;
        CHECK(read(aacb::build(p).bytes).audio.vbr);
        p.streams[0].vbr_only_frame = 100;
        CHECK(!read(aacb::build(p).bytes).audio.vbr);
    }
    SECTION("one frame") {
        const aacb::Built b = aacb::build(stream_of(1));
        for (const bool exact : {false, true}) {
            const FileModel m = read(b.bytes, options(exact));
            CHECK(m.audio.samples == 1024);
            CHECK(m.audio.samples_exact == exact);
            CHECK(m.audio.bitrate_nominal == 107u * 8 * 44100 / 1024);
            CHECK(m.diagnostics.entries().empty());
        }
    }
    SECTION("a single frame that runs past the end: a warning; the estimate is unknown, the walk counts nothing") {
        const aacb::Bytes f = slice(aacb::build(stream_of(1)).bytes, 0, 60);
        const FileModel m = read(f);
        CHECK(m.audio.samples == 0);
        CHECK(m.audio.bitrate_nominal == 0);
        CHECK(m.audio.bitrate_average == 0);
        CHECK(has(m, Severity::Warning, "the first frame has a length of 107 bytes and runs past the end of the audio (60 bytes are left)"));
        CHECK(count(m, Severity::Warning) == 1);
        const FileModel x = read(f, options(true));
        CHECK(x.audio.samples == 0);
        CHECK(x.audio.samples_exact);
        CHECK(has(x, Severity::Warning, "the frame at 0 has a length of 107 bytes"));
        CHECK(count(x, Severity::Warning) == 1);
        CHECK(has(x, Severity::Warning, "runs past the end of the audio (60 bytes are left)"));
        CHECK(names(*child(x.layout, "audio")) == Names{"cut frame"});
        CHECK(x.audio_ranges.ranges[0].length == 60);
    }
}

TEST_CASE("aac reader: the walk's limits", "[aac-reader]") {
    SECTION("a gap longer than limits.max_scan_without_structure ends the walk: a warning, the rest is damaged, the count is not exact") {
        aacb::Params p = stream_of(10);
        p.streams.resize(2);
        p.streams[1].frames = 10;
        p.streams[1].sfi = 3;   // another stream: 10 x 107 bytes the walk cannot use
        aacb::Params q = p;
        q.streams.resize(3);
        q.streams[2].frames = 5;
        q.streams[2].seed = 4;
        const aacb::Built b = aacb::build(q);
        ag4::ReaderOptions o = options(true);
        o.limits.max_scan_without_structure = 500;
        const FileModel m = read(b.bytes, o);
        CHECK(!m.audio.samples_exact);
        CHECK(m.audio.samples == 10 * 1024);
        CHECK(has(m, Severity::Warning, "no frame found within 500 bytes behind the damage at " + std::to_string(10 * 107)));
        const LayoutNode* au = child(m.layout, "audio");
        REQUIRE(au != nullptr);
        CHECK(names(*au) == Names{"frames", "damaged"});
        CHECK(au->children[1].range.offset == 10 * 107);
        CHECK(au->children[1].range.end() == b.bytes.size());
        CHECK(au->children[1].state == Understanding::Damaged);
        // with the default bound the walk resynchronises behind the other stream
        const FileModel n = read(b.bytes, options(true));
        CHECK(n.audio.samples_exact);
        CHECK(n.audio.samples == 15 * 1024);
        CHECK(names(*child(n.layout, "audio")) == Names{"frames", "damaged", "frames"});
    }
    SECTION("the bytes searched in all gaps beyond limits.max_scan_bytes_per_analysis: WorkBudgetExceeded") {
        aacb::Params p = stream_of(10);
        p.streams.resize(3);
        p.streams[1].sfi = 3;
        p.streams[2].seed = 4;
        const aacb::Bytes f = aacb::build(p).bytes;
        ag4::ReaderOptions o = options(true);
        o.limits.max_scan_bytes_per_analysis = 500;
        CHECK(status_of(f, o) == AG4_WORK_BUDGET_EXCEEDED);
        CHECK(status_of(f, options(false)) == 0);   // without the walk: no search
        o.limits.max_scan_bytes_per_analysis = 5000;
        CHECK(status_of(f, o) == 0);
        // the walk stops at what is left of the budget: it does not read a long gap to the end first
        aacb::Params big = stream_of(10);
        big.streams.resize(3);
        big.streams[1].sfi = 3;
        big.streams[1].frames = 4000;   // about 430 KB of another stream
        big.streams[2].seed = 4;
        const aacb::Bytes g = aacb::build(big).bytes;
        const ag4::MemorySource mem{std::span<const std::byte>(g)};
        const ag4::CountingSource counting(mem);
        o.limits.max_scan_bytes_per_analysis = 2000;
        CHECK_THROWS_AS(ag4::read_aac(counting, o), ag4::Failure);
        CHECK(counting.bytes() < 200000);
    }
    SECTION("more regions than the layout lists: the rest is one damaged node with an information; the count stays exact") {
        aacb::Params p = stream_of(1100);
        p.streams[0].block_bytes = {10};
        for (unsigned i = 1; i <= 1100; ++i) p.streams[0].inside.push_back({i, aacb::TagSpec::id3v2(4)});
        const aacb::Built b = aacb::build(p);
        const FileModel m = read(b.bytes, options(true));
        CHECK(m.audio.samples == 1100 * 1024);
        CHECK(m.audio.samples_exact);
        const LayoutNode* au = child(m.layout, "audio");
        REQUIRE(au != nullptr);
        size_t id3 = 0;
        for (const LayoutNode& c : au->children) id3 += c.name == "id3v2";
        CHECK(id3 == ag4::kAacMaxRegionNodes);
        CHECK(au->children.back().name == "frames and gaps");
        CHECK(au->children.back().state == Understanding::Damaged);
        CHECK(au->children.back().range.offset == b.e.id3v2_inside[ag4::kAacMaxRegionNodes - 1].offset + b.e.id3v2_inside[ag4::kAacMaxRegionNodes - 1].size);
        CHECK(au->children.back().range.end() == b.bytes.size());
        CHECK(has(m, Severity::Info, std::to_string(1100 - ag4::kAacMaxRegionNodes) + " more regions of the walk"));
        CHECK(has(m, Severity::Info, " more findings of the walk are not kept"));
        CHECK(au->children.size() == 2 * ag4::kAacMaxRegionNodes + 1);
        CHECK(m.diagnostics.entries().size() <= ag4::Diagnostics::kMaxEntries);
        // without the walk: nothing of this
        const FileModel d = read(b.bytes);
        CHECK(d.diagnostics.entries().empty());
        CHECK(names(*child(d.layout, "audio")).empty());
    }
}

TEST_CASE("aac reader: the channels for channel configuration 0 (Decision 4)", "[aac-reader]") {
    SECTION("the PCE with CRC and with several blocks in the later frames") {
        aacb::Params p;
        p.streams[0].channel_config = 0;
        p.streams[0].pce = aacb::pce_51();
        p.streams[0].blocks = {3};   // the first frame has one block (the builder's rule), the others three
        p.streams[0].crc = true;
        const FileModel m = read(aacb::build(p).bytes);
        CHECK(m.audio.channels == 6);
        CHECK(m.audio.mode == ChannelMode::Multichannel);
        CHECK(m.diagnostics.entries().empty());
    }
    SECTION("a mono PCE") {
        aacb::Params p;
        p.streams[0].channel_config = 0;
        p.streams[0].pce = aacb::pce_mono();
        const FileModel m = read(aacb::build(p).bytes);
        CHECK(m.audio.channels == 1);
        CHECK(m.audio.mode == ChannelMode::Mono);
    }
    SECTION("the PCE cut by the end of the file (the first frame runs past it)") {
        aacb::Params p = stream_of(1);
        p.streams[0].channel_config = 0;
        p.streams[0].pce = aacb::pce_51();
        const aacb::Bytes f = aacb::build(p).bytes;
        const FileModel m = read(slice(f, 0, 9));
        CHECK(m.audio.channels == 0);
        CHECK(categories(m).count("pce_truncated") == 1);
        CHECK(read(slice(f, 0, 7)).audio.channels == 0);   // no byte of the block
        CHECK(read(slice(f, 0, 60)).audio.channels == 6);
    }
    SECTION("a CRC header of nine bytes cut at seven or eight bytes") {
        aacb::Params p = stream_of(1);
        p.streams[0].channel_config = 0;
        p.streams[0].pce = aacb::pce_stereo();
        p.streams[0].crc = true;
        const aacb::Bytes f = aacb::build(p).bytes;
        for (const uint64_t n : {7u, 8u, 9u}) {
            CAPTURE(n);
            const FileModel m = read(slice(f, 0, n));
            CHECK(m.audio.channels == 0);
            CHECK(categories(m).count("pce_truncated") == 1);
        }
        CHECK(read(slice(f, 0, 30)).audio.channels == 2);
    }
}

TEST_CASE("aac reader: ADIF", "[aac-reader]") {
    SECTION("the header cut by the end of the file: Truncated") {
        aacb::Params p;
        p.adif = aacb::Adif{};
        p.adif->body_bytes = 0;
        const aacb::Bytes f = aacb::build(p).bytes;
        for (uint64_t n = 4; n < f.size(); ++n) {
            CAPTURE(n);
            CHECK(status_of(slice(f, 0, n)) == AG4_TRUNCATED);
        }
        const FileModel m = read(f);
        CHECK(m.audio.samples == 0);
        CHECK(names(*child(m.layout, "audio")) == Names{"header"});
    }
    SECTION("the header read is bounded by limits.max_scan_without_structure") {
        aacb::Params p;
        p.adif = aacb::Adif{};
        const aacb::Built b = aacb::build(p);
        ag4::ReaderOptions o;
        o.limits.max_scan_without_structure = b.e.adif_header_size;
        CHECK(status_of(b.bytes, o) == 0);
        o.limits.max_scan_without_structure = b.e.adif_header_size - 1;
        CHECK(status_of(b.bytes, o) == AG4_TRUNCATED);
    }
    SECTION("a reserved sampling frequency index in the first PCE: the rate is unknown, a warning") {
        aacb::Params p;
        p.adif = aacb::Adif{};
        p.adif->pces = {aacb::pce_stereo(13)};
        const FileModel m = read(aacb::build(p).bytes);
        CHECK(m.audio.sample_rate == 0);
        CHECK(m.audio.samples == 0);
        CHECK(has(m, Severity::Warning, "reserved sampling frequency index 13"));
    }
    SECTION("a bit rate of 1") {
        aacb::Params p;
        p.adif = aacb::Adif{};
        p.adif->bit_rate = 1;
        p.adif->body_bytes = 3001;
        const FileModel m = read(aacb::build(p).bytes);
        CHECK(m.audio.samples == uint64_t{3001} * 8 * 44100);
    }
    SECTION("ADIF behind junk") {
        aacb::Params p;
        p.adif = aacb::Adif{};
        p.gap_junk = 50;
        const FileModel m = read(aacb::build(p).bytes);
        CHECK(has(m, Severity::Warning, "50 bytes in front of the ADIF header are no tag"));
    }
}

TEST_CASE("aac reader: the tags and the field priority", "[aac-reader]") {
    aacb::TagSpec front = aacb::TagSpec::id3v2(4);
    front.title = "Front";
    aacb::TagSpec ape = aacb::TagSpec::ape();
    ape.title = "Ape";
    aacb::TagSpec v1 = aacb::TagSpec::id3v1();
    v1.title = "V1";
    SECTION("APE -> ID3v2 -> ID3v1 -> Lyrics3") {
        aacb::Params p;
        p.front = {front};
        p.back = {ape, v1};
        CHECK(field(read(aacb::build(p).bytes), ag4::Field::Title) == std::vector<std::string>{"Ape"});
        p.back = {v1};
        CHECK(field(read(aacb::build(p).bytes), ag4::Field::Title) == std::vector<std::string>{"Front"});
        p.front.clear();
        p.back = {aacb::TagSpec::lyrics3v2(), v1};
        CHECK(field(read(aacb::build(p).bytes), ag4::Field::Title) == std::vector<std::string>{"V1"});
        p.back = {aacb::TagSpec::lyrics3v2(5)};
        CHECK(field(read(aacb::build(p).bytes), ag4::Field::Title) == std::vector<std::string>{"xxxxx"});
    }
    SECTION("an ID3v2 tag inside the stream is no tag of the model and gives no field") {
        aacb::Params p;
        p.streams[0].inside = {{3, front}};
        const FileModel m = read(aacb::build(p).bytes, options(true));
        CHECK(m.tags.empty());
        CHECK(field(m, ag4::Field::Title).empty());
    }
    SECTION("the limits: tags and memory") {
        aacb::Params p;
        p.front = {front};
        p.back = {ape, v1};
        const aacb::Bytes f = aacb::build(p).bytes;
        ag4::ReaderOptions o;
        o.limits.max_tags_per_file = 2;
        CHECK(status_of(f, o) == AG4_LIMIT_EXCEEDED);
        o.limits.max_tags_per_file = 3;
        CHECK(status_of(f, o) == 0);
        o = ag4::ReaderOptions{};
        o.limits.max_memory_per_handle = 256;
        CHECK(status_of(f, o) == AG4_LIMIT_EXCEEDED);
        // the memory of the analysis is charged for a file without tags as well (the layout, the walk)
        const aacb::Bytes g = aacb::build(aacb::Params{}).bytes;
        ag4::ReaderOptions t;
        t.limits.max_memory_per_handle = 64;
        CHECK(status_of(g, t) == AG4_LIMIT_EXCEEDED);
        t.exact_frame_scan = true;
        CHECK(status_of(g, t) == AG4_LIMIT_EXCEEDED);
    }
    SECTION("the walk's findings count against max_memory_per_handle") {
        aacb::Params p = stream_of(400);
        for (unsigned i = 1; i <= 400; ++i) p.streams[0].inside.push_back({i, aacb::TagSpec::id3v2(4)});
        const aacb::Bytes f = aacb::build(p).bytes;
        const FileModel ok = read(f, options(true));
        CHECK(ok.audio.samples == 400 * 1024);
        // a limit that the model fits without the walk but not with its regions and issues held
        ag4::ReaderOptions o = options(true);
        o.limits.max_memory_per_handle = 40000;
        CHECK(status_of(f, options(false)) == 0);
        ag4::ReaderOptions d = options(false);
        d.limits.max_memory_per_handle = 40000;
        CHECK(status_of(f, d) == 0);
        CHECK(status_of(f, o) == AG4_LIMIT_EXCEEDED);
    }
}

TEST_CASE("aac reader: aac_tag_scan_start is the end of the first header", "[aac-reader]") {
    const auto start_of = [](const aacb::Bytes& f, uint64_t audio) {
        const ag4::MemorySource s{std::span<const std::byte>(f)};
        return ag4::aac_tag_scan_start(s, audio);
    };
    aacb::Params p;
    CHECK(start_of(aacb::build(p).bytes, 0) == 7);
    p.front = {aacb::TagSpec::id3v2(3, 500)};
    const aacb::Built tagged = aacb::build(p);
    REQUIRE(tagged.e.first_frame > 500);
    CHECK(start_of(tagged.bytes, tagged.e.first_frame) == tagged.e.first_frame + 7);

    aacb::Adif three;
    three.copyright_id_present = true;
    three.vbr = true;
    three.pces = {aacb::pce_51(), aacb::pce_mono(), aacb::pce_stereo()};
    for (const aacb::Adif& a : {aacb::Adif{}, three}) {
        aacb::Params q;
        q.front = {aacb::TagSpec::id3v2(4)};
        q.adif = a;
        const aacb::Built b = aacb::build(q);
        const uint64_t header = aacb::build_adif_header(a).size();
        CHECK(start_of(b.bytes, b.e.first_frame) == b.e.first_frame + header);
        const aacb::Bytes cut = slice(b.bytes, 0, b.e.first_frame + header - 1);
        try {
            start_of(cut, b.e.first_frame);
            FAIL("a cut ADIF header");
        } catch (const ag4::Failure& f) {
            CHECK(f.status() == AG4_TRUNCATED);
        }
    }
}

TEST_CASE("aac reader: errors and truncation", "[aac-reader]") {
    SECTION("no frame and no ADIF header") {
        CHECK(status_of(aacb::Bytes{}) == AG4_UNSUPPORTED_FORMAT);
        CHECK(status_of(aacb::Bytes(5000, std::byte{0})) == AG4_UNSUPPORTED_FORMAT);
        CHECK(status_of(kId3) == AG4_UNSUPPORTED_FORMAT);
        CHECK(status_of(cat(kId3, aacb::Bytes(6, std::byte{0xFF}))) == AG4_UNSUPPORTED_FORMAT);
        CHECK(status_of(aacb::build_tag(aacb::TagSpec::id3v1())) == AG4_UNSUPPORTED_FORMAT);
    }
    SECTION("junk is searched within limits.max_scan_without_structure bytes behind the tags") {
        aacb::Params p;
        p.front = {aacb::TagSpec::id3v2(3)};
        p.gap_junk = 200;
        const aacb::Built b = aacb::build(p);
        ag4::ReaderOptions o;
        o.limits.max_scan_without_structure = 200;
        CHECK(status_of(b.bytes, o) == 0);
        o.limits.max_scan_without_structure = 199;
        CHECK(status_of(b.bytes, o) == AG4_UNSUPPORTED_FORMAT);
        // one byte of junk is junk
        p.gap_junk = 1;
        const FileModel m = read(aacb::build(p).bytes);
        REQUIRE(child(m.layout, "junk") != nullptr);
        CHECK(child(m.layout, "junk")->range.length == 1);
        CHECK(has(m, Severity::Warning, "1 bytes in front of the first frame are no tag"));
    }
    SECTION("a tag at the end never starts inside the first frame header") {
        // a frame header, filler, and an APEv1 footer whose size makes the tag start at offset 3, inside the header
        aacb::Header h;
        h.frame_length = 139;
        aacb::Bytes f = aacb::encode_header(h);
        f.resize(107, std::byte{0x11});
        aacb::Bytes footer;
        aacb::detail::append_text(footer, "APETAGEX");
        aacb::detail::put_le(footer, 1000, 4);
        aacb::detail::put_le(footer, 136, 4);   // 139 - 3
        aacb::detail::put_le(footer, 0, 4);
        aacb::detail::put_le(footer, 0, 4);
        aacb::detail::put_le(footer, 0, 8);
        f = cat(f, footer);
        REQUIRE(f.size() == 139);
        const FileModel m = read(f);
        CHECK(m.tags.empty());
        CHECK(m.audio_ranges.ranges[0].end() == 139);
        // the same footer with a size that makes the tag start behind the header is a tag
        f[107 + 12] = std::byte{132};   // starts at 7
        const FileModel n = read(f);
        CHECK(n.tags.size() == 1);
        CHECK(n.audio_ranges.ranges[0].end() == 7);
    }
    SECTION("a file cut at every position never fails otherwise than documented") {
        for (const char* which : {"lc_44k_stereo", "id3v2_front_ape_id3v1_back", "pce_51_48k", "adif_three_pce_vbr_copyright_comment", "id3v2_inside_two",
                                  "concat_a_b_a_resync", "blocks_mixed_crc", "adif_id3v2_front_id3v1_back"}) {
            aacb::for_each_example([&](const std::string& name, const aacb::Params& p) {
                if (name != which) return;
                const aacb::Bytes f = aacb::build(p).bytes;
                for (uint64_t n = 0; n <= f.size(); ++n) {
                    for (const bool exact : {false, true}) {
                        CAPTURE(name, n, exact);
                        const int s = status_of(slice(f, 0, n), options(exact));
                        CHECK((s == 0 || s == AG4_UNSUPPORTED_FORMAT || s == AG4_TRUNCATED));
                    }
                }
            });
        }
    }
}

TEST_CASE("aac reader: through ag4_open, the dispatch, the properties, the ranges and the fields", "[aac-reader]") {
    SECTION("ADTS with an ID3v2 tag in front and an APE and ID3v1 tag behind, without and with AG4_OPT_EXACT_FRAME_SCAN") {
        aacb::Params p;
        p.front = {aacb::TagSpec::id3v2(4)};
        p.back = {aacb::TagSpec::ape(), aacb::TagSpec::id3v1()};
        p.streams[0].frames = 30;
        p.streams[0].id = 1;
        p.streams[0].sfi = 3;
        p.streams[0].channel_config = 6;
        p.streams[0].profile = 0;
        const aacb::Built b = aacb::build(p);
        for (const bool exact : {false, true}) {
            CAPTURE(exact);
            const Opened o(b.bytes, exact);
            REQUIRE(o.status == AG4_OK);
            ag4_identity id{};
            id.struct_size = sizeof id;
            REQUIRE(ag4_get_identity(o.file, &id, nullptr) == AG4_OK);
            CHECK(id.container == AG4_CONTAINER_AAC_ADTS);
            CHECK(id.codec == AG4_CODEC_AAC);
            CHECK(id.version == 20);
            CHECK(id.profile == 1);
            CHECK(id.confidence == 100);
            ag4_audio_properties a{};
            a.struct_size = sizeof a;
            REQUIRE(ag4_get_audio_properties(o.file, &a, nullptr) == AG4_OK);
            CHECK(a.sample_rate == 48000);
            CHECK(a.channels == 6);
            CHECK(a.channel_mode == AG4_CHANNEL_MODE_MULTICHANNEL);
            CHECK(a.bits_per_sample == 0);
            CHECK(a.samples == 30 * 1024);
            CHECK(a.samples_exact == (exact ? 1 : 0));
            CHECK(a.duration_ms == 30 * 1024 * 1000 / 48000);
            CHECK(a.audio_start == static_cast<int64_t>(b.e.first_frame));
            CHECK(a.audio_end == static_cast<int64_t>(b.e.audio_end));
            int64_t pairs[4] = {};
            int32_t n = 0;
            REQUIRE(ag4_get_audio_ranges(o.file, nullptr, pairs, 2, &n, nullptr) == AG4_OK);
            CHECK(n == 1);
            CHECK(pairs[0] == static_cast<int64_t>(b.e.first_frame));
            CHECK(pairs[1] == static_cast<int64_t>(b.e.audio_end - b.e.first_frame));
            char buf[64] = {};
            int32_t needed = 0;
            REQUIRE(ag4_get_field(o.file, AG4_FIELD_TITLE, buf, sizeof buf, &needed, nullptr) == AG4_OK);
            CHECK(std::string(buf) == "Synthetic");
        }
    }
    SECTION("an ADTS stream with an ID3v2 tag inside: the walk's information only with the option") {
        aacb::Params p;
        p.streams[0].inside = {{4, aacb::TagSpec::id3v2(3)}};
        const aacb::Built b = aacb::build(p);
        for (const bool exact : {false, true}) {
            CAPTURE(exact);
            const Opened o(b.bytes, exact);
            REQUIRE(o.status == AG4_OK);
            ag4_audio_properties a{};
            a.struct_size = sizeof a;
            REQUIRE(ag4_get_audio_properties(o.file, &a, nullptr) == AG4_OK);
            if (exact) CHECK(a.samples == 8 * 1024);
            else CHECK(a.samples == static_cast<int64_t>(expected_estimate(b)));
            int64_t ids[4] = {};
            int32_t count = -1;
            REQUIRE(ag4_list_tags(o.file, ids, 4, &count, nullptr) == AG4_OK);
            CHECK(count == 0);
        }
    }
    SECTION("ADIF") {
        aacb::Params p;
        p.adif = aacb::Adif{};
        p.front = {aacb::TagSpec::id3v2(3)};
        const aacb::Built b = aacb::build(p);
        const Opened o(b.bytes);
        REQUIRE(o.status == AG4_OK);
        ag4_identity id{};
        id.struct_size = sizeof id;
        REQUIRE(ag4_get_identity(o.file, &id, nullptr) == AG4_OK);
        CHECK(id.container == AG4_CONTAINER_AAC_ADIF);
        CHECK(id.codec == AG4_CODEC_AAC);
        CHECK(id.version == 20);
        CHECK(id.profile == 2);
        ag4_audio_properties a{};
        a.struct_size = sizeof a;
        REQUIRE(ag4_get_audio_properties(o.file, &a, nullptr) == AG4_OK);
        CHECK(a.samples == 2000 * 8 * 44100 / 128000);
        CHECK(a.samples_exact == 0);
        CHECK(a.bitrate_nominal == 128000);
        CHECK(a.audio_start == static_cast<int64_t>(b.e.first_frame));
    }
    SECTION("the probe's view and the reader's agree for a file directly behind the tags") {
        const aacb::Bytes f = aacb::build(aacb::Params{}).bytes;
        const ag4::MemorySource s{std::span<const std::byte>(f)};
        CHECK(ag4::probe(s, "aac", ag4::Limits{}).container == Container::AacAdts);
        CHECK(Opened(f, false, "").status == AG4_OK);   // the extension does not matter
    }
}

TEST_CASE("aac reader: a source that is a BlockCache of the caller is used as it is", "[aac-reader]") {
    const aacb::Bytes f = aacb::build(aacb::Params{}).bytes;
    const ag4::MemorySource s{std::span<const std::byte>(f)};
    ag4::ReaderOptions o;
    o.source_is_cached = true;
    CHECK(ag4::read_aac(s, o).audio.sample_rate == 44100);
}

// ---- the files that only the extension makes ADTS (owner's decisions D1 and D2 of M2.6h, 2026-10-25): the cases of the corpus survey, ag4_open with the
// extension of the name (status, identity, audio range) and without it (UnsupportedFormat, as before)

namespace {

struct ExtensionCase {
    std::string name;
    aacb::Bytes bytes;
    uint64_t first_frame;   // where the audio range must begin
    uint64_t frames;        // the frames of the stream in the exact mode
    bool probe_without_extension = false;   // the probe finds it without the extension too (a chain behind the tags)
};

aacb::Bytes with_synchsafe_size(aacb::Bytes b, uint32_t declared) {
    b[6] = static_cast<std::byte>((declared >> 21) & 0x7F);
    b[7] = static_cast<std::byte>((declared >> 14) & 0x7F);
    b[8] = static_cast<std::byte>((declared >> 7) & 0x7F);
    b[9] = static_cast<std::byte>(declared & 0x7F);
    return b;
}

std::vector<ExtensionCase> extension_cases() {
    std::vector<ExtensionCase> r;
    const auto add = [&](const std::string& name, const aacb::Params& p) {
        const aacb::Built b = aacb::build(p);
        r.push_back({name, b.bytes, b.e.first_frame, b.e.frames});
    };
    aacb::for_each_example([&](const std::string& name, const aacb::Params& p) {
        if (name == "junk_before_first_frame" || name == "zeros_between_tag_and_first_frame" || name == "zeros_and_junk_after_tag" ||
            name == "id3v2_inside_after_second_frame")
            add("example " + name, p);
    });
    {   // junk behind a tag of each version
        for (const int version : {2, 3, 4}) {
            aacb::Params p;
            p.front = {aacb::TagSpec::id3v2(version, 40)};
            p.gap_zeros = 100;
            p.gap_junk = 33;
            add("id3v2." + std::to_string(version) + " zeros and junk", p);
        }
    }
    {   // one and two frames, with and without a tag, mono
        aacb::Params p;
        p.streams[0].frames = 1;
        add("one frame", p);
        p.front = {aacb::TagSpec::id3v2(3)};
        add("one frame, id3v2", p);
        p.front.clear();
        p.streams[0].channel_config = 1;
        add("one frame, mono", p);
        p.streams[0].frames = 2;
        p.front = {aacb::TagSpec::id3v2(4)};
        add("two frames, id3v2", p);
        r.back().probe_without_extension = true;   // two frames and the end of the file: the old rule of the probe (c11_two_frames)
    }
    {   // an ID3v2 tag that says 50 bytes too many (the tag ends inside the first frame), and one that runs past the end of the file
        aacb::Params p;
        p.front = {aacb::TagSpec::id3v2(4, 150)};
        const aacb::Built b = aacb::build(p);
        const uint64_t tag = b.e.tags_front.at(0).size;
        aacb::Bytes plus50 = b.bytes;
        const aacb::Bytes head = with_synchsafe_size(slice(b.bytes, 0, 10), static_cast<uint32_t>(tag - 10 + 50));
        std::copy(head.begin(), head.end(), plus50.begin());
        r.push_back({"id3v2 size + 50", plus50, b.frame_offsets.at(1), b.e.frames - 1});   // the first frame is eaten by the tag
        aacb::Bytes past = b.bytes;
        const aacb::Bytes head2 = with_synchsafe_size(slice(b.bytes, 0, 10), 1u << 20);
        std::copy(head2.begin(), head2.end(), past.begin());
        r.push_back({"id3v2 size past the end", past, b.e.first_frame, b.e.frames});
    }
    {   // a reserved sampling index in the first frame, valid ones behind
        const aacb::Built b = aacb::build(aacb::Params{});
        aacb::Bytes f = b.bytes;
        const size_t o = static_cast<size_t>(b.frame_offsets.at(0));
        f[o + 2] = static_cast<std::byte>((static_cast<unsigned>(f[o + 2]) & ~0x3Cu) | (13u << 2));
        r.push_back({"first frame with the sampling index 13", f, b.frame_offsets.at(1), b.e.frames - 1});
    }
    {   // frames of 8191 bytes: the head of 16 KiB of the probe holds two frames and 2 bytes of the third header (a chain without the extension, D-fix)
        aacb::Params p;
        p.streams[0].block_bytes = {8191 - 7};
        p.streams[0].frames = 4;
        add("frames of 8191 bytes", p);
        r.back().probe_without_extension = true;
    }
    return r;
}

}  // namespace

TEST_CASE("aac reader: files that only the extension makes AAC (D1, D2): ag4_open with the extension, none without", "[aac-reader]") {
    for (const ExtensionCase& c : extension_cases()) {
        CAPTURE(c.name);
        for (const bool exact : {false, true}) {
            CAPTURE(exact);
            for (const char* ext : {"aac", "AAC", ".adts", "adif", ".ADIF"}) {   // D6: each of the three extensions accepts both kinds
                CAPTURE(ext);
                const Opened o(c.bytes, exact, ext);
                REQUIRE(o.status == AG4_OK);
                ag4_identity id{};
                id.struct_size = sizeof id;
                REQUIRE(ag4_get_identity(o.file, &id, nullptr) == AG4_OK);
                CHECK(id.container == AG4_CONTAINER_AAC_ADTS);
                CHECK(id.codec == AG4_CODEC_AAC);
                CHECK(id.confidence == 100);   // the reader read it
                ag4_audio_properties a{};
                a.struct_size = sizeof a;
                REQUIRE(ag4_get_audio_properties(o.file, &a, nullptr) == AG4_OK);
                CHECK(a.audio_start == static_cast<int64_t>(c.first_frame));
                CHECK((a.sample_rate == 44100 || a.sample_rate == 0));
                if (exact) {
                    CHECK(a.samples_exact == 1);
                    CHECK(a.samples == static_cast<int64_t>(c.frames * 1024));
                }
            }
            for (const char* ext : {"", "mp3", "wv", "aacx", "adifx"}) {
                CAPTURE(ext);
                const Opened o(c.bytes, exact, ext);
                if (c.probe_without_extension) CHECK(o.status == AG4_OK);
                else CHECK(o.status == AG4_UNSUPPORTED_FORMAT);
            }
        }
    }
}

TEST_CASE("aac reader: the tag at the start is kept where the tag is valid (D1)", "[aac-reader]") {
    aacb::Params p;
    p.front = {aacb::TagSpec::id3v2(3, 40)};
    p.gap_zeros = 300;
    const aacb::Built b = aacb::build(p);
    const Opened o(b.bytes, false, "aac");
    REQUIRE(o.status == AG4_OK);
    ag4_audio_properties a{};
    a.struct_size = sizeof a;
    REQUIRE(ag4_get_audio_properties(o.file, &a, nullptr) == AG4_OK);
    CHECK(a.audio_start == static_cast<int64_t>(b.e.first_frame));
    CHECK(a.audio_start == static_cast<int64_t>(b.e.tags_front.at(0).size + 300));
    int64_t ids[8];
    int32_t n = 0;
    REQUIRE(ag4_list_tags(o.file, ids, 8, &n, nullptr) == AG4_OK);
    CHECK(n == 1);
}

TEST_CASE("aac reader: ADIF behind junk opens with each of the extensions aac, adts and adif (D6), with none else", "[aac-reader]") {
    aacb::Params p;
    p.adif = aacb::Adif{};
    p.front = {aacb::TagSpec::id3v2(3)};
    p.gap_junk = 200;
    const aacb::Built b = aacb::build(p);
    for (const char* ext : {"adif", "ADIF", ".Adif", "aac", ".AAC", "adts"}) {   // D6: each extension accepts both kinds
        CAPTURE(ext);
        const Opened o(b.bytes, false, ext);
        REQUIRE(o.status == AG4_OK);
        ag4_identity id{};
        id.struct_size = sizeof id;
        REQUIRE(ag4_get_identity(o.file, &id, nullptr) == AG4_OK);
        CHECK(id.container == AG4_CONTAINER_AAC_ADIF);
    }
    for (const char* ext : {"", "mp3", "wv"}) {
        CAPTURE(ext);
        CHECK(Opened(b.bytes, false, ext).status == AG4_UNSUPPORTED_FORMAT);
    }
}

TEST_CASE("aac reader: an ID3v1 tag in front of an APE tag at the end is no tag, its bytes are audio (D3)", "[aac-reader]") {
    aacb::Params p;
    p.back = {aacb::TagSpec::id3v1(), aacb::TagSpec::ape(2000, true)};
    const aacb::Built b = aacb::build(p);
    REQUIRE(b.e.tags_back.size() == 1);
    for (const bool exact : {false, true}) {
        CAPTURE(exact);
        const FileModel m = read(b.bytes, options(exact));
        REQUIRE(m.tags.size() == 1);
        CHECK(m.tags[0].type == TagType::Ape2);
        CHECK(m.audio_ranges.ranges[0].end() == b.e.tags_back[0].offset);
        CHECK(m.audio_ranges.ranges[0].end() - m.audio_ranges.ranges[0].offset == b.e.audio_end - b.e.first_frame);
        if (exact) CHECK(has(m, Severity::Warning, "belong to no frame"));
    }
    // ID3v1 as the last bytes of the file is a tag, as before
    aacb::Params q;
    q.back = {aacb::TagSpec::ape(2000, true), aacb::TagSpec::id3v1()};
    CHECK(read(aacb::build(q).bytes).tags.size() == 2);
}
