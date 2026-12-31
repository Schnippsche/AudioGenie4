// SPDX-License-Identifier: LGPL-2.1-or-later
// The WavPack reader on files of the builder (tests/support/wavpack_builder.hpp, written from docs/formats/wavpack-sources.md and checked against
// tools/check/wavpack_reference.py, ffprobe and mutagen) and on hand-made blocks.  Every expected value comes from the parameters the builder was given,
// from the builder's report of the layout it wrote, from the format rules of the digest or from the decisions of the plan for M2.6f (Decisions 1 to 6, "Decided:
// the sample rate of DSD files"), never from the reader.  Every model is checked for a consistent layout that covers every byte, consistent
// tags and valid ranges.
//
// The reader deliberately differs from the Python reference in one place: it does not walk the block sequence when the channel info 0x0d is missing
// (Decision 3: the channel count of the first block, with a warning), so the builder's Expected::channels of "ch3_no_channel_info" (the sum over a sequence)
// is not the expectation there.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/probe.hpp"
#include "formats/wavpack.hpp"
#include "formats/wavpack_reader.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "model/tags.hpp"
#include "support/id3v2_builder.hpp"
#include "support/memory_io.hpp"
#include "support/wavpack_builder.hpp"
#include "tags/fields.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace wvb = testsupport::wvb;
namespace apeb = testsupport::apeb;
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

void check_model(const FileModel& m, uint64_t size) {
    CHECK(ag4::layout_is_consistent(m.layout, size));
    CHECK(ag4::layout_covered_bytes(m.layout) == size);
    CHECK(ag4::tags_consistent(m, size));
    CHECK(ag4::ranges_valid(m.audio_ranges, size));
}

ag4::ReaderOptions wv_options() {
    ag4::ReaderOptions o;
    o.extension_hint = "wv";
    return o;
}

FileModel read(const wvb::Bytes& b, const ag4::ReaderOptions& o = wv_options()) {
    const ag4::MemorySource s{std::span<const std::byte>(b)};
    FileModel m = ag4::read_wavpack(s, o);
    check_model(m, b.size());
    return m;
}

int status_of(const wvb::Bytes& b, const ag4::ReaderOptions& o = wv_options()) {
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

std::vector<std::string> names(const LayoutNode& n) {
    std::vector<std::string> r;
    for (const LayoutNode& c : n.children) r.push_back(c.name);
    return r;
}

using Names = std::vector<std::string>;

const LayoutNode* child(const LayoutNode& n, std::string_view name) {
    for (const LayoutNode& c : n.children)
        if (c.name == name) return &c;
    return nullptr;
}

std::vector<std::string> field(const FileModel& m, ag4::Field f) { return ag4::field_values(m, f); }

wvb::Bytes cat(wvb::Bytes a, const wvb::Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

wvb::Bytes bytes_of(std::initializer_list<int> v) {
    wvb::Bytes b;
    for (const int x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}

wvb::Bytes slice(const wvb::Bytes& b, uint64_t from, uint64_t to) {
    return wvb::Bytes(b.begin() + static_cast<std::ptrdiff_t>(from), b.begin() + static_cast<std::ptrdiff_t>(to));
}

const wvb::Bytes kId3 = ib::tag_bytes(3, 0, cat(ib::frame("TIT2", ib::b({0, 'F', 'r', 'o', 'n', 't'}), 0, 3), ib::frame("TPE1", ib::b({0, 'I', 'D', '3'}), 0, 3)));

// The audio range of concept 8, as the builder wrote it: from the first block to the tags at the end.
void check_range(const FileModel& m, uint64_t from, uint64_t to) {
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.exact);
    CHECK(!m.audio_ranges.in_sample_order);
    CHECK(m.audio_ranges.ranges[0].offset == from);
    CHECK(m.audio_ranges.ranges[0].end() == to);
    CHECK(m.audio_ranges.limit == to);
}

// A block with audio: a stereo sequence of its own (INITIAL and FINAL), 44,100 Hz, 16 bits, 1000 samples, the file 3000 samples long.
wvb::BlockSpec audio_block() {
    wvb::BlockSpec b;
    b.total_samples = 3000;
    return b;
}

wvb::Bytes one(const wvb::BlockSpec& b, const wvb::Tags& t = {}) { return wvb::build_blocks({b}, t).bytes; }

// A sub-block of arbitrary bytes.
wvb::SubBlock sub(uint8_t id, size_t n, bool large = false) { return wvb::SubBlock{id, wvb::Bytes(n, std::byte{0x11}), large, std::nullopt}; }

// ag4_open through custom I/O over the bytes
struct Opened {
    testsupport::MemoryStream stream;
    ag4_io io{};
    ag4_file* file = nullptr;
    ag4_status status = AG4_OK;
    explicit Opened(const wvb::Bytes& data, const char* extension = "wv") {
        stream.data = data;
        io = testsupport::memory_io(stream, extension);
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.io = &io;
        status = ag4_open(nullptr, &o, &file, nullptr);
    }
    ~Opened() { ag4_close(file); }
    Opened(const Opened&) = delete;
    Opened& operator=(const Opened&) = delete;
};

std::string hex_of(const wvb::Bytes& b) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (const std::byte x : b) {
        s += d[(static_cast<unsigned>(x) >> 4) & 15];
        s += d[static_cast<unsigned>(x) & 15];
    }
    return s;
}

// What the model of an example file must say; the same for every file the builder can make.
void check_example(const std::string& name, const wvb::Params& p) {
    CAPTURE(name);
    const wvb::Built b = wvb::build(p);
    const wvb::Expected& e = b.e;

    if (p.version < 0x402 || p.version > 0x410) {   // Decision 1
        CHECK(status_of(b.bytes) == AG4_UNSUPPORTED_FORMAT);
        const Opened o(b.bytes);
        CHECK(o.status == AG4_UNSUPPORTED_FORMAT);
        CHECK(o.file == nullptr);
        return;
    }
    const FileModel m = read(b.bytes);

    CHECK(m.format.container == Container::WavPack);
    CHECK(m.format.codec == Codec::WavPack);
    CHECK(m.format.raw_codec_id == 0);
    CHECK(m.format.version == p.version);
    CHECK(m.format.confidence == 100);
    CHECK(m.format.profile == ((e.hybrid ? 2 : 1) | (e.is_float ? 0x10 : 0) | (e.dsd ? 0x20 : 0)));

    const ag4::AudioProperties& a = m.audio;
    CHECK(a.sample_rate == e.sample_rate);
    CHECK(a.rate_multiplier == e.rate_multiplier);
    CHECK(a.bits_per_sample == e.bits);
    CHECK(!a.samples_exact);
    CHECK(a.vbr);
    // Decision 3 for a sequence of several blocks without 0x0d: the count of the first block, with a warning (the builder's sum over the sequence is the
    // Python reference's rule, not the reader's)
    const bool no_info_sequence = name == "ch3_no_channel_info";
    if (no_info_sequence) {
        CHECK(a.channels == 2);
        CHECK(a.mode == ChannelMode::Stereo);
    } else {
        CHECK(a.channels == e.channels);
        CHECK(a.mode == (e.channels == 1 ? ChannelMode::Mono : (e.channels == 2 ? ChannelMode::Stereo : ChannelMode::Multichannel)));
    }
    CHECK(a.speaker_mask == (e.has_mask ? e.channel_mask : 0u));
    // Decision 2: total_samples of the first block; the blocks are not summed.  Unknown, or a first block that does not start at 0: no duration.
    CHECK(a.samples == (e.total_known ? e.total_samples : 0u));
    // the average bit rate over the audio range
    const uint64_t range_bytes = b.tag_start - e.audio_start;
    CHECK(a.bitrate_average == (a.samples > 0 ? range_bytes * 8 * e.sample_rate / a.samples : 0u));
    CHECK(a.bitrate_nominal == a.bitrate_average);

    // warnings: exactly those of the decided rules
    const std::set<std::string> warned = {"total_unknown", "first_block_index_not_zero", "first_block_index_40bit", "ch3_no_channel_info", "cksize_past_end"};
    if (warned.count(name)) {
        CHECK(count(m, Severity::Warning) == 1);
    } else {
        CHECK(count(m, Severity::Warning) == 0);
    }
    if (name == "total_unknown") CHECK(has(m, Severity::Warning, "total number of samples is unknown"));
    if (name == "first_block_index_not_zero") CHECK(has(m, Severity::Warning, "starts at sample 5000, not 0"));
    if (name == "cksize_past_end") CHECK(has(m, Severity::Warning, "the last block of " + std::to_string(b.block_sizes.back() + 100) + " bytes runs past"));
    if (name == "ch3_no_channel_info") CHECK(has(m, Severity::Warning, "no channel info 0x0d"));
    if (p.md5) CHECK(has(m, Severity::Info, "the MD5 of the original audio data is " + hex_of(wvb::detail::filler(99, 16))));
    if (p.flags.reserved27) CHECK(has(m, Severity::Info, "reserved flag bit 27"));

    // the audio range: the first block up to the tags at the end
    check_range(m, e.audio_start, b.tag_start);

    // the tags
    const size_t tag_count = (p.tags.front.empty() ? 0 : 1) + (p.tags.ape_tag ? 1 : 0) + (p.tags.id3v1 ? 1 : 0);
    CHECK(m.tags.size() == tag_count);
    for (const ag4::TagInstance& t : m.tags) CHECK(t.position == (t.range.offset < e.audio_start ? ag4::TagPosition::Start : ag4::TagPosition::End));
    if (p.tags.ape_tag) {
        bool found = false;
        for (const ag4::TagInstance& t : m.tags)
            if (t.type == TagType::Ape2) {
                found = true;
                CHECK(t.range.offset == b.ape_tag_offset);
                CHECK(t.range.length == b.ape_tag_size);
            }
        CHECK(found);
    }

    // the layout: the tags at the start, a node per block up to the first audio block (its header and sub-blocks), the blocks not read, the last block
    // (deviation 1), the tags at the end
    const size_t audio_index = static_cast<size_t>(e.first_audio_block);
    const uint64_t audio_end = b.block_offsets[audio_index] + b.block_sizes[audio_index];
    const size_t last_index = b.block_offsets.size() - 1;
    Names expect;
    if (!p.tags.front.empty()) expect.push_back("id3v2");
    for (size_t i = 0; i <= audio_index; ++i) expect.push_back("block");
    if (last_index > audio_index + 1) expect.push_back("blocks");
    if (last_index > audio_index) expect.push_back("block");
    if (p.tags.ape_tag) expect.push_back("ape");
    if (p.tags.id3v1) expect.push_back("id3v1");
    CHECK(names(m.layout) == expect);
    size_t k = p.tags.front.empty() ? 0 : 1;
    REQUIRE(m.layout.children.size() > k + audio_index);
    for (size_t i = 0; i < audio_index; ++i) {
        const LayoutNode& meta = m.layout.children[k + i];   // a block without audio: metadata, no children
        CHECK(meta.range.offset == b.block_offsets[i]);
        CHECK(meta.range.length == b.block_sizes[i]);
        CHECK(meta.children.empty());
    }
    const LayoutNode& blk = m.layout.children[k + audio_index];
    CHECK(blk.range.offset == b.block_offsets[audio_index]);
    CHECK(blk.range.end() == audio_end);
    REQUIRE(blk.children.size() >= 2);
    CHECK(blk.children[0].name == "header");
    CHECK(blk.children[0].range.offset == blk.range.offset);
    CHECK(blk.children[0].range.length == 32);
    bool bitstream = false;
    for (size_t i = 1; i < blk.children.size(); ++i) {
        CHECK(blk.children[i].name.rfind("sub-block 0x", 0) == 0);
        if (blk.children[i].name == "sub-block 0x0a") bitstream = true;
    }
    CHECK(bitstream);
    if (last_index > audio_index + 1) {
        const LayoutNode* rest = child(m.layout, "blocks");
        REQUIRE(rest != nullptr);
        CHECK(rest->range.offset == audio_end);
        CHECK(rest->range.end() == b.block_offsets[last_index]);
    }
    if (last_index > audio_index) {
        const LayoutNode& last = m.layout.children[k + audio_index + (last_index > audio_index + 1 ? 2 : 1)];
        CHECK(last.name == "block");
        CHECK(last.range.offset == b.block_offsets[last_index]);
        CHECK(last.range.end() == b.tag_start);   // the builder's blocks end at the tags, or are cut there (cksize_past_end)
        CHECK(last.state == (name == "cksize_past_end" ? Understanding::Damaged : Understanding::Understood));
    }
}

}  // namespace

TEST_CASE("wavpack reader: every example file of the builder", "[wavpack-reader]") {
    size_t n = 0;
    wvb::for_each_example([&](const std::string& name, const wvb::Params& p, const std::vector<std::string>&) {
        check_example(name, p);
        ++n;
    });
    CHECK(n > 60);
}

TEST_CASE("wavpack reader: the channels (Decision 3)", "[wavpack-reader]") {
    SECTION("a single block takes the flag; 0x0d gives the mask, a differing count is an information") {
        wvb::BlockSpec b = audio_block();
        b.flags.mono = true;
        b.channel_info = wvb::ChannelInfo{2, 1, 3, 3};
        FileModel m = read(one(b));
        CHECK(m.audio.channels == 1);
        CHECK(m.audio.mode == ChannelMode::Mono);
        CHECK(m.audio.speaker_mask == 3);
        CHECK(has(m, Severity::Info, "the channel info says 2 channels, the block (a sequence of its own) 1"));
        CHECK(count(m, Severity::Warning) == 0);

        b.flags.mono = false;   // stereo block, 0x0d says 6
        b.channel_info = wvb::ChannelInfo{6, 1, 0x3F, 3};
        m = read(one(b));
        CHECK(m.audio.channels == 2);
        CHECK(m.audio.mode == ChannelMode::Stereo);
        CHECK(m.audio.speaker_mask == 0x3F);
        CHECK(has(m, Severity::Info, "the channel info says 6 channels, the block (a sequence of its own) 2"));
        CHECK(count(m, Severity::Warning) == 0);

        b.channel_info = wvb::ChannelInfo{2, 1, 3, 3};   // agreeing: no information
        m = read(one(b));
        CHECK(m.audio.channels == 2);
        CHECK(m.audio.speaker_mask == 3);
        CHECK(count(m, Severity::Info) == 0);
        CHECK(count(m, Severity::Warning) == 0);
    }
    SECTION("the first block of a sequence of several takes 0x0d") {
        wvb::BlockSpec first = audio_block();
        first.flags.final_block = false;
        first.channel_info = wvb::ChannelInfo{3, 2, 7, 3};
        wvb::BlockSpec last = audio_block();
        last.flags.initial = false;
        last.flags.mono = true;
        const FileModel m = read(wvb::build_blocks({first, last}).bytes);
        CHECK(m.audio.channels == 3);
        CHECK(m.audio.mode == ChannelMode::Multichannel);
        CHECK(m.audio.speaker_mask == 7);
        CHECK(m.diagnostics.entries().empty());
    }
    SECTION("the new form of 0x0d, 6 and 7 bytes") {
        for (const int size : {6, 7}) {
            CAPTURE(size);
            wvb::BlockSpec first = audio_block();
            first.flags.final_block = false;
            first.channel_info = wvb::ChannelInfo{300, 150, 0x12345678, size};
            const FileModel m = read(one(first));
            CHECK(m.audio.channels == 0);   // more than 255
            CHECK(has(m, Severity::Warning, "300 channels, more than 255"));
            CHECK(m.audio.mode == ChannelMode::Unknown);
        }
        wvb::BlockSpec first = audio_block();
        first.flags.final_block = false;
        first.channel_info = wvb::ChannelInfo{255, 128, 0x00ABCDEF, 7};
        const FileModel m = read(one(first));
        CHECK(m.audio.channels == 255);
        CHECK(m.audio.speaker_mask == 0x00ABCDEF);
    }
    SECTION("0x0d with 0 channels in a sequence of several blocks is a warning, the block's count is taken") {
        wvb::BlockSpec first = audio_block();
        first.flags.final_block = false;
        first.channel_info = wvb::ChannelInfo{0, 1, 3, 3};
        FileModel m = read(one(first));
        CHECK(m.audio.channels == 2);
        CHECK(has(m, Severity::Warning, "the channel info says 0 channels: the count of the block, 2, is taken"));
        first.flags.mono = true;
        m = read(one(first));
        CHECK(m.audio.channels == 1);
        CHECK(has(m, Severity::Warning, "says 0 channels"));
    }
    SECTION("no 0x0d in a sequence of several blocks: the count of the first block, a warning (the sequence is not walked)") {
        wvb::BlockSpec first = audio_block();
        first.flags.final_block = false;
        wvb::BlockSpec last = audio_block();
        last.flags.initial = false;
        last.flags.mono = true;
        FileModel m = read(wvb::build_blocks({first, last}).bytes);
        CHECK(m.audio.channels == 2);
        CHECK(has(m, Severity::Warning, "has no channel info 0x0d"));
        first.flags.mono = true;
        m = read(wvb::build_blocks({first, last}).bytes);
        CHECK(m.audio.channels == 1);
        CHECK(has(m, Severity::Warning, "has no channel info 0x0d"));
        CHECK(count(m, Severity::Warning) == 1);
    }
    SECTION("a block that is only INITIAL, only FINAL or neither is not a sequence of its own: 0x0d decides") {
        for (const int which : {0, 1, 2}) {   // only INITIAL, only FINAL, neither
            CAPTURE(which);
            wvb::BlockSpec b = audio_block();
            b.flags.initial = which == 0;
            b.flags.final_block = which == 1;
            b.channel_info = wvb::ChannelInfo{4, 2, 0x33, 3};
            FileModel m = read(one(b));
            CHECK(m.audio.channels == 4);
            CHECK(count(m, Severity::Info) == 0);
            b.channel_info.reset();
            m = read(one(b));
            CHECK(m.audio.channels == 2);
            CHECK(has(m, Severity::Warning, "has no channel info 0x0d"));
        }
    }
    SECTION("a single block without 0x0d is clean") {
        wvb::BlockSpec b = audio_block();
        b.flags.mono = true;
        const FileModel m = read(one(b));
        CHECK(m.audio.channels == 1);
        CHECK(m.audio.speaker_mask == 0);
        CHECK(m.diagnostics.entries().empty());
    }
}

TEST_CASE("wavpack reader: the sample rate", "[wavpack-reader]") {
    SECTION("the table") {
        for (unsigned i = 0; i < wvb::kRates.size(); ++i) {
            CAPTURE(i);
            wvb::BlockSpec b = audio_block();
            b.flags.rate = i;
            const FileModel m = read(one(b));
            CHECK(m.audio.sample_rate == wvb::kRates[i]);
            CHECK(m.diagnostics.entries().empty());
        }
    }
    SECTION("index 15 with 0x27 of 3 and of 4 bytes") {
        wvb::BlockSpec b = audio_block();
        b.flags.rate = 15;
        b.custom_rate = 48001;
        FileModel m = read(one(b));
        CHECK(m.audio.sample_rate == 48001);
        CHECK(m.diagnostics.entries().empty());
        b.custom_rate.reset();
        b.before = {wvb::SubBlock{wvb::kIdSampleRate, bytes_of({0x04, 0x03, 0x02, 0x01}), false, std::nullopt}};
        m = read(one(b));
        CHECK(m.audio.sample_rate == 0x01020304);
        CHECK(m.diagnostics.entries().empty());
    }
    SECTION("the first 0x27 is the one used") {
        wvb::BlockSpec b = audio_block();
        b.flags.rate = 15;
        b.before = {wvb::SubBlock{wvb::kIdSampleRate, bytes_of({0x01, 0x7D, 0x00}), false, std::nullopt}};   // 32001
        b.custom_rate = 48001;
        CHECK(read(one(b)).audio.sample_rate == 32001);
    }
    SECTION("index 15 without 0x27, or with an unusable one: 0 and a warning") {
        wvb::BlockSpec b = audio_block();
        b.flags.rate = 15;
        FileModel m = read(one(b));
        CHECK(m.audio.sample_rate == 0);
        CHECK(has(m, Severity::Warning, "the rate index 15 (custom) without a usable sub-block 0x27"));
        CHECK(m.audio.bitrate_average == 0);
        b.before = {wvb::SubBlock{wvb::kIdSampleRate, bytes_of({1, 2, 3, 4, 5}), false, std::nullopt}};
        m = read(one(b));
        CHECK(m.audio.sample_rate == 0);
        CHECK(has(m, Severity::Warning, "sample rate sub-block of 5 bytes"));
        CHECK(has(m, Severity::Warning, "the rate index 15 (custom) without a usable sub-block 0x27"));
    }
    SECTION("a standard index with 0x27: the table rate and an information") {
        wvb::BlockSpec b = audio_block();
        b.custom_rate = 48000;   // the index is 9 = 44,100
        const FileModel m = read(one(b));
        CHECK(m.audio.sample_rate == 44100);
        CHECK(has(m, Severity::Info, "a custom sample rate of 48000 with the standard rate index 9: the table rate 44100 is taken"));
        CHECK(count(m, Severity::Warning) == 0);
    }
    SECTION("a rate above 2^31 - 1 (4 bytes) makes the duration unknown") {
        wvb::BlockSpec b = audio_block();
        b.flags.rate = 15;
        b.before = {wvb::SubBlock{wvb::kIdSampleRate, bytes_of({0x00, 0x00, 0x00, 0x80}), false, std::nullopt}};
        const FileModel m = read(one(b));
        CHECK(m.audio.sample_rate == 0x80000000u);
        CHECK(m.audio.samples == 0);
        CHECK(has(m, Severity::Warning, "the sample rate 2147483648 is above 2147483647"));
        b.before = {wvb::SubBlock{wvb::kIdSampleRate, bytes_of({0xFF, 0xFF, 0xFF, 0x7F}), false, std::nullopt}};
        const FileModel n = read(one(b));
        CHECK(n.audio.samples == 3000);
        CHECK(count(n, Severity::Warning) == 0);
    }
}

TEST_CASE("wavpack reader: DSD, float and the bits per sample", "[wavpack-reader]") {
    SECTION("the flag only: the header rate x 1, the multiplier 1, 0 bits") {
        wvb::BlockSpec b = audio_block();
        b.flags.dsd = true;
        const FileModel m = read(one(b));
        CHECK(m.audio.sample_rate == 44100);
        CHECK(m.audio.rate_multiplier == 1);
        CHECK(m.audio.bits_per_sample == 0);
        CHECK(m.format.profile == 0x21);
        CHECK(m.diagnostics.entries().empty());
    }
    SECTION("0x0e: the multiplier is 1 << shift, the sample rate is the header rate x the multiplier") {
        for (const uint8_t shift : std::initializer_list<uint8_t>{0, 1, 3, 4, 5, 15}) {
            CAPTURE(int{shift});
            wvb::BlockSpec b = audio_block();
            b.flags.dsd = true;
            b.dsd_shift = shift;
            const FileModel m = read(one(b));
            CHECK(m.audio.sample_rate == 44100u << shift);
            CHECK(m.audio.rate_multiplier == (1u << shift));
            CHECK(m.diagnostics.entries().empty());
        }
    }
    SECTION("the duration of a DSD file: samples / sample_rate (44100, shift 3 -> 352800 Hz)") {
        wvb::BlockSpec b = audio_block();
        b.flags.dsd = true;
        b.dsd_shift = 3;
        b.total_samples = 352800;
        const FileModel m = read(one(b));
        CHECK(m.audio.sample_rate == 352800);
        CHECK(m.audio.rate_multiplier == 8);
        CHECK(m.audio.samples == 352800);
        CHECK(m.audio.samples / m.audio.sample_rate == 1);   // one second
    }
    SECTION("a DSD rate above 4294967295: the sample rate is 0 with a warning") {
        wvb::BlockSpec b = audio_block();
        b.flags.dsd = true;
        b.flags.rate = 14;   // 192000
        b.dsd_shift = 31;
        const FileModel m = read(one(b));
        CHECK(m.audio.sample_rate == 0);
        CHECK(m.audio.rate_multiplier == 0x80000000u);
        CHECK(has(m, Severity::Warning, "is above 4294967295"));
        CHECK(count(m, Severity::Warning) == 1);
        // a custom rate of 2^31 with the shift 1 is the same case
        wvb::BlockSpec c = audio_block();
        c.flags.dsd = true;
        c.flags.rate = 15;
        c.before = {wvb::SubBlock{wvb::kIdSampleRate, bytes_of({0x00, 0x00, 0x00, 0x80}), false, std::nullopt}};
        c.dsd_shift = 1;
        const FileModel n = read(one(c));
        CHECK(n.audio.sample_rate == 0);
        CHECK(has(n, Severity::Warning, "is above 4294967295"));
    }
    SECTION("an unusable 0x0e: a warning, the multiplier 1") {
        wvb::BlockSpec b = audio_block();
        b.flags.dsd = true;
        b.before = {wvb::SubBlock{wvb::kIdDsd, bytes_of({32, 0}), false, std::nullopt}};
        FileModel m = read(one(b));
        CHECK(m.audio.rate_multiplier == 1);
        CHECK(has(m, Severity::Warning, "DSD rate shift 32 is above 31: the sub-block is not used"));
        b.before = {wvb::SubBlock{wvb::kIdDsd, {}, false, std::nullopt}};
        m = read(one(b));
        CHECK(m.audio.rate_multiplier == 1);
        CHECK(has(m, Severity::Warning, "the DSD sub-block has no data"));
    }
    SECTION("a 0x0e in a file without the DSD flag is ignored") {
        wvb::BlockSpec b = audio_block();
        b.dsd_shift = 3;
        const FileModel m = read(one(b));
        CHECK(m.audio.rate_multiplier == 0);
        CHECK(m.audio.bits_per_sample == 16);
        CHECK(m.format.profile == 1);
    }
    SECTION("float is 32 bits, DSD wins over float") {
        wvb::BlockSpec b = audio_block();
        b.flags.is_float = true;
        b.flags.bytes_per_sample = 3;
        FileModel m = read(one(b));
        CHECK(m.audio.bits_per_sample == 32);
        CHECK(m.format.profile == 0x11);
        b.flags.dsd = true;
        b.flags.hybrid = true;
        m = read(one(b));
        CHECK(m.audio.bits_per_sample == 0);
        CHECK(m.format.profile == (2 | 0x10 | 0x20));
    }
    SECTION("the bytes per sample") {
        for (int bytes = 1; bytes <= 4; ++bytes) {
            wvb::BlockSpec b = audio_block();
            b.flags.bytes_per_sample = bytes;
            CHECK(read(one(b)).audio.bits_per_sample == static_cast<unsigned>(bytes * 8));
        }
    }
    SECTION("the profile: lossless 1, hybrid 2") {
        wvb::BlockSpec b = audio_block();
        CHECK(read(one(b)).format.profile == 1);
        b.flags.hybrid = true;
        CHECK(read(one(b)).format.profile == 2);
    }
}

TEST_CASE("wavpack reader: the duration (Decision 2)", "[wavpack-reader]") {
    SECTION("total_samples of the first block, not exact") {
        const FileModel m = read(one(audio_block()));
        CHECK(m.audio.samples == 3000);
        CHECK(!m.audio.samples_exact);
        CHECK(m.diagnostics.entries().empty());
    }
    SECTION("a first audio block that does not start at sample 0: no duration, a warning") {
        for (const uint64_t index : {1ull, 0xFFFFFFFFull, 0x100000000ull, 0xFF00000000ull}) {
            CAPTURE(index);
            wvb::BlockSpec b = audio_block();
            b.block_index = index;
            const FileModel m = read(one(b));
            CHECK(m.audio.samples == 0);
            CHECK(m.audio.bitrate_average == 0);
            CHECK(has(m, Severity::Warning, "the first block with audio starts at sample " + std::to_string(index) + ", not 0"));
            CHECK(m.audio.sample_rate == 44100);
        }
    }
    SECTION("the low 32 bits all ones: unknown, whatever the upper byte says") {
        for (const uint64_t total : {0xFFFFFFFFull, 0x1FFFFFFFFull, 0xFFFFFFFFFFull}) {
            CAPTURE(total);
            wvb::BlockSpec b = audio_block();
            b.total_samples = total;
            const FileModel m = read(one(b));
            CHECK(m.audio.samples == 0);
            CHECK(has(m, Severity::Warning, "the total number of samples is unknown (all ones)"));
        }
    }
    SECTION("a 40-bit total is read exactly") {
        for (const uint64_t total : {0xFFFFFFFEull, 0x100000000ull, 0x123456789ull, 0xFEFFFFFFFEull}) {
            CAPTURE(total);
            wvb::BlockSpec b = audio_block();
            b.total_samples = total;
            const FileModel m = read(one(b));
            CHECK(m.audio.samples == total);
            CHECK(count(m, Severity::Warning) == 0);
        }
    }
    SECTION("the blocks behind the first are not read: a different total or index there changes nothing") {
        wvb::BlockSpec second = audio_block();
        second.block_index = 1000;
        second.total_samples = 7;
        wvb::BlockSpec third = second;
        third.version = 0x300;   // would be rejected if it were read as the first block; the last block is checked for its end only
        const FileModel m = read(wvb::build_blocks({audio_block(), second, third}).bytes);
        CHECK(m.audio.samples == 3000);
        CHECK(m.diagnostics.entries().empty());
        CHECK(names(m.layout) == Names{"block", "blocks", "block"});
    }
}

TEST_CASE("wavpack reader: blocks without audio in front of the first audio block", "[wavpack-reader]") {
    wvb::Params p;
    p.sequences = 2;
    const wvb::BlockSpec header = wvb::meta_block(p, 0, true);
    const wvb::BlockSpec trailer = wvb::meta_block(p, 0, false);
    SECTION("the walk hops them: a block node each, then the audio block with header and sub-blocks, then the rest") {
        const wvb::Built b = wvb::build_blocks({header, trailer, audio_block(), audio_block()});
        const FileModel m = read(b.bytes);
        CHECK(names(m.layout) == Names{"block", "block", "block", "block"});
        REQUIRE(m.layout.children.size() == 4);
        for (size_t i = 0; i < 4; ++i) {
            CHECK(m.layout.children[i].range.offset == b.block_offsets[i]);
            CHECK(m.layout.children[i].range.length == b.block_sizes[i]);
        }
        CHECK(m.layout.children[0].children.empty());
        CHECK(m.layout.children[1].children.empty());
        CHECK(names(m.layout.children[2]) == Names{"header", "sub-block 0x0a"});
        CHECK(m.layout.children[2].children[0].range.length == 32);
        CHECK(m.layout.children[2].children[1].range.offset == b.block_offsets[2] + 32);
        CHECK(m.layout.children[3].range.offset == b.block_offsets[3]);
        CHECK(m.layout.children[3].range.end() == b.bytes.size());
        CHECK(m.audio.sample_rate == 44100);
        CHECK(m.audio.samples == 3000);
        CHECK(m.diagnostics.entries().empty());
        check_range(m, 0, b.bytes.size());
    }
    SECTION("the format comes from the audio block, not from the first block") {
        wvb::BlockSpec odd = header;
        odd.flags.rate = 1;   // 8,000 Hz in a block without audio
        odd.flags.mono = true;
        odd.version = 0x405;
        const FileModel m = read(wvb::build_blocks({odd, audio_block()}).bytes);
        CHECK(m.audio.sample_rate == 44100);
        CHECK(m.audio.channels == 2);
        CHECK(m.format.version == 0x405);   // the version is the first block's
    }
    SECTION("no audio block at all: the format is known, the properties are not") {
        wvb::Tags t;
        t.ape_tag = true;
        const wvb::Built b = wvb::build_blocks({header, trailer}, t);
        const FileModel m = read(b.bytes);
        CHECK(m.format.container == Container::WavPack);
        CHECK(m.format.codec == Codec::WavPack);
        CHECK(m.format.version == 0x410);
        CHECK(m.format.confidence == 100);
        CHECK(m.audio.sample_rate == 0);
        CHECK(m.audio.channels == 0);
        CHECK(m.audio.samples == 0);
        CHECK(m.audio.bitrate_average == 0);
        CHECK(has(m, Severity::Warning, "no block with audio up to the tags at the end"));
        CHECK(count(m, Severity::Warning) == 1);
        CHECK(names(m.layout) == Names{"block", "block", "ape"});
        check_range(m, 0, b.tag_start);
        CHECK(m.tags.size() == 1);
        const Opened o(b.bytes);
        CHECK(o.status == AG4_OK);
    }
    SECTION("a file of one header-only block without sub-blocks and without audio") {
        wvb::BlockSpec bare;
        bare.block_samples = 0;
        bare.bitstream_bytes = 0;
        const wvb::Bytes f = one(bare);
        REQUIRE(f.size() == 32);
        const FileModel m = read(f);
        CHECK(m.audio.sample_rate == 0);
        CHECK(has(m, Severity::Warning, "no block with audio"));
        check_range(m, 0, 32);
    }
    SECTION("junk where the next header is expected: a warning and an unaccounted Opaque node") {
        for (const size_t n : {50u, 31u, 10u, 1u}) {
            CAPTURE(n);
            const wvb::Built b = wvb::build_blocks({header});
            const FileModel m = read(cat(b.bytes, wvb::Bytes(n, std::byte{0x5A})));
            CHECK(names(m.layout) == Names{"block", "unaccounted data"});
            const LayoutNode* u = child(m.layout, "unaccounted data");
            REQUIRE(u != nullptr);
            CHECK(u->range.offset == b.bytes.size());
            CHECK(u->range.length == n);
            CHECK(u->state == Understanding::Opaque);
            CHECK(has(m, Severity::Warning, "no block header at " + std::to_string(b.bytes.size())));
            CHECK(has(m, Severity::Warning, std::to_string(n) + " bytes behind are not accounted for"));
            check_range(m, 0, b.bytes.size() + n);
            CHECK(m.audio.sample_rate == 0);
        }
        // fewer than 32 bytes left up to the tags at the end
        wvb::Tags t;
        t.id3v1 = true;
        const wvb::Built b = wvb::build_blocks({header}, t);
        wvb::Bytes f = slice(b.bytes, 0, b.id3v1_offset);
        f = cat(cat(f, wvb::Bytes(20, std::byte{'w'})), slice(b.bytes, b.id3v1_offset, b.bytes.size()));
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "only 20 bytes are left up to the tags at the end"));
        CHECK(names(m.layout) == Names{"block", "unaccounted data", "id3v1"});
        check_range(m, 0, b.id3v1_offset + 20);
    }
    SECTION("junk (a wrong magic) in front of the audio block of the walk") {
        const wvb::Built b = wvb::build_blocks({header});
        const FileModel m = read(cat(cat(b.bytes, wvb::Bytes(40, std::byte{0x00})), wvb::build_block(audio_block())));
        CHECK(names(m.layout) == Names{"block", "unaccounted data"});   // the walk stops at the junk, the audio block behind it is not found
        CHECK(m.audio.sample_rate == 0);
    }
    SECTION("a block without audio that runs past the end: cut, a warning, and the format is unknown") {
        wvb::BlockSpec meta = header;
        meta.ck_delta = 100000;
        const wvb::Built b = wvb::build_blocks({meta});
        const FileModel m = read(b.bytes);
        CHECK(has(m, Severity::Warning, "runs past the tags at the end (or the end of the file) at " + std::to_string(b.bytes.size()) + ": it is cut there"));
        CHECK(has(m, Severity::Warning, "no block with audio"));
        CHECK(names(m.layout) == Names{"block"});
        CHECK(m.layout.children[0].range.end() == b.bytes.size());
    }
    SECTION("the hops are bounded by limits.max_scan_without_structure bytes behind the first block") {
        const wvb::Built one_meta = wvb::build_blocks({header});
        const uint64_t hop = one_meta.bytes.size();
        const std::vector<wvb::BlockSpec> specs = {header, header, header, header, audio_block()};
        ag4::ReaderOptions o = wv_options();
        o.limits.max_scan_without_structure = hop;   // the second block starts exactly hop bytes behind the first: allowed
        FileModel m = read(wvb::build_blocks(specs).bytes, o);
        CHECK(names(m.layout) == Names{"block", "block", "blocks"});
        CHECK(has(m, Severity::Warning, "no block with audio within " + std::to_string(hop) + " bytes behind the first block"));
        CHECK(m.audio.sample_rate == 0);
        const LayoutNode* rest = child(m.layout, "blocks");
        REQUIRE(rest != nullptr);
        CHECK(rest->range.offset == 2 * hop);
        o.limits.max_scan_without_structure = hop - 1;
        m = read(wvb::build_blocks(specs).bytes, o);
        CHECK(names(m.layout) == Names{"block", "blocks"});
        o.limits.max_scan_without_structure = 4 * hop;   // the audio block lies exactly 4 hops behind
        m = read(wvb::build_blocks(specs).bytes, o);
        CHECK(m.audio.sample_rate == 44100);
        CHECK(count(m, Severity::Warning) == 0);
    }
}

TEST_CASE("wavpack reader: a block that runs past the tags at the end is cut there", "[wavpack-reader]") {
    wvb::Params p;
    p.sequences = 1;
    p.ck_delta_last = 100;
    SECTION("APEv2 behind") {
        p.tags.ape_tag = true;
        const wvb::Built b = wvb::build(p);
        const FileModel m = read(b.bytes);
        CHECK(has(m, Severity::Warning, "runs past the tags at the end (or the end of the file) at " + std::to_string(b.tag_start) + ": it is cut there"));
        CHECK(count(m, Severity::Warning) == 1);
        CHECK(names(m.layout) == Names{"block", "ape"});
        CHECK(m.layout.children[0].range.end() == b.tag_start);
        check_range(m, 0, b.tag_start);   // not to the end of the file
        REQUIRE(m.tags.size() == 1);
        CHECK(m.tags[0].range.offset == b.ape_tag_offset);
        CHECK(m.audio.sample_rate == 44100);
    }
    SECTION("ID3v1 behind") {
        p.tags.id3v1 = true;
        const wvb::Built b = wvb::build(p);
        const FileModel m = read(b.bytes);
        CHECK(has(m, Severity::Warning, "it is cut there"));
        check_range(m, 0, b.id3v1_offset);
    }
    SECTION("the end of the file") {
        const wvb::Built b = wvb::build(p);
        const FileModel m = read(b.bytes);
        CHECK(has(m, Severity::Warning, "it is cut there"));
        check_range(m, 0, b.bytes.size());
    }
    SECTION("a block that fits exactly is no warning") {
        p.ck_delta_last = 0;
        p.tags.ape_tag = true;
        const FileModel m = read(wvb::build(p).bytes);
        CHECK(count(m, Severity::Warning) == 0);
    }
}

// Task 7 (owner, 2026-10-22): a first block with audio and no bitstream is an info, when all its sub-blocks were walked.
TEST_CASE("wavpack reader: a first block with audio without a bitstream", "[wavpack-reader]") {
    wvb::BlockSpec b = audio_block();
    b.bitstream_bytes = 0;
    b.before = {sub(wvb::kIdDummy, 4)};
    SECTION("an info; the format is read") {
        const FileModel m = read(one(b));
        CHECK(has(m, Severity::Info, "the first block with audio has no bitstream 0x0a: its samples cannot be decoded"));
        CHECK(count(m, Severity::Warning) == 0);
        CHECK(m.audio.sample_rate == 44100);
        CHECK(m.audio.samples == 3000);
    }
    SECTION("with the bitstream: no info") {
        b.bitstream_bytes = 40;
        CHECK(read(one(b)).diagnostics.entries().empty());
    }
    SECTION("a DSD block holds its audio in 0x0e: no info") {
        b.flags.dsd = true;
        b.dsd_shift = 2;
        const FileModel m = read(one(b));
        CHECK(m.diagnostics.entries().empty());
        CHECK(m.audio.rate_multiplier == 4);
    }
    SECTION("0x0e in a block without the DSD flag is no bitstream: the info") {
        b.dsd_shift = 2;
        CHECK(has(read(one(b)), Severity::Info, "has no bitstream 0x0a"));
    }
    SECTION("not when the sub-blocks behind the bound of the read are not walked") {
        b.before = {sub(wvb::kIdDummy, 50), sub(wvb::kIdDummy, 50)};
        b.bitstream_bytes = 40;
        ag4::ReaderOptions o = wv_options();
        o.limits.max_scan_without_structure = 60;
        const FileModel m = read(one(b), o);
        CHECK(!has(m, Severity::Info, "has no bitstream"));
        CHECK(has(m, Severity::Info, "are not read"));
    }
}

// Deviation 1 (owner, 2026-10-22): the last block, found by a search backward from the tags at the end; the blocks in between are not read.
TEST_CASE("wavpack reader: the last block is checked for its end", "[wavpack-reader]") {
    const auto three = [](const wvb::Tags& t = {}) { return wvb::build_blocks({audio_block(), audio_block(), audio_block()}, t); };
    const auto junk = [](size_t n) { return wvb::Bytes(n, std::byte{0x5A}); };
    const auto insert = [](wvb::Bytes f, uint64_t at, const wvb::Bytes& what) {
        f.insert(f.begin() + static_cast<std::ptrdiff_t>(at), what.begin(), what.end());
        return f;
    };
    SECTION("a last block that ends at the end: no diagnostic, the blocks between are one node") {
        const wvb::Built b = three();
        const FileModel m = read(b.bytes);
        CHECK(m.diagnostics.entries().empty());
        CHECK(names(m.layout) == Names{"block", "blocks", "block"});
        CHECK(m.layout.children[1].range.offset == b.block_offsets[1]);
        CHECK(m.layout.children[1].range.end() == b.block_offsets[2]);
        CHECK(m.layout.children[2].range.offset == b.block_offsets[2]);
        CHECK(m.layout.children[2].state == Understanding::Understood);
        check_range(m, 0, b.bytes.size());
    }
    SECTION("a cut file: the last block runs past the end; the range keeps the end of the file") {
        const wvb::Built b = three();
        const wvb::Bytes f = slice(b.bytes, 0, b.bytes.size() - 10);
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "the last block of " + std::to_string(b.block_sizes[2]) + " bytes runs past the tags at the end (or the end of the file) at " +
                                            std::to_string(f.size()) + ": it is cut"));
        CHECK(count(m, Severity::Warning) == 1);
        CHECK(names(m.layout) == Names{"block", "blocks", "block"});
        CHECK(m.layout.children[2].state == Understanding::Damaged);
        CHECK(m.layout.children[2].range.end() == f.size());
        check_range(m, 0, f.size());
    }
    SECTION("a cut header at the end: the last block is cut") {
        const wvb::Built b = three();
        const wvb::Bytes f = slice(b.bytes, 0, b.block_offsets[2] + 14);
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "the last block has only 14 bytes up to the tags at the end (or the end of the file): it is cut"));
        CHECK(count(m, Severity::Warning) == 1);
        CHECK(names(m.layout) == Names{"block", "blocks", "block"});
        CHECK(m.layout.children[2].range.offset == b.block_offsets[2]);
        CHECK(m.layout.children[2].state == Understanding::Damaged);
        check_range(m, 0, f.size());
    }
    SECTION("junk behind the last block, at the end of the file: the range ends at the block") {
        const wvb::Built b = three();
        const wvb::Bytes f = cat(b.bytes, junk(500));
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "500 bytes behind the last block are no block: they are not accounted for"));
        CHECK(count(m, Severity::Warning) == 1);
        CHECK(names(m.layout) == Names{"block", "blocks", "block", "unaccounted data"});
        CHECK(m.layout.children[3].state == Understanding::Opaque);
        CHECK(m.layout.children[3].range.offset == b.bytes.size());
        REQUIRE(m.audio_ranges.ranges.size() == 1);
        CHECK(m.audio_ranges.ranges[0].offset == 0);
        CHECK(m.audio_ranges.ranges[0].end() == b.bytes.size());
        CHECK(m.audio_ranges.limit == f.size());
        // the average bit rate over the blocks only
        CHECK(m.audio.bitrate_average == b.bytes.size() * 8 * 44100 / 3000);
    }
    SECTION("junk in front of an APEv2 tag: the range ends at the block, the tag is read") {
        wvb::Tags t;
        t.ape_tag = true;
        const wvb::Built b = three(t);
        const wvb::Bytes f = insert(b.bytes, b.tag_start, junk(300));
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "300 bytes behind the last block are no block"));
        CHECK(names(m.layout) == Names{"block", "blocks", "block", "unaccounted data", "ape"});
        CHECK(m.audio_ranges.ranges[0].end() == b.tag_start);
        CHECK(m.tags.size() == 1);
    }
    SECTION("a magic whose header does not parse behind the last block is junk, too") {
        const wvb::Built b = three();
        const wvb::Bytes bad = cat(bytes_of({'w', 'v', 'p', 'k'}), wvb::Bytes(40, std::byte{0}));   // ckSize 0
        const FileModel m = read(cat(b.bytes, bad));
        CHECK(has(m, Severity::Warning, "44 bytes behind the last block are no block"));
        CHECK(m.audio_ranges.ranges[0].end() == b.bytes.size());
    }
    SECTION("junk behind the only block: it is no block") {
        const wvb::Bytes block = one(audio_block());
        const FileModel m = read(cat(block, junk(300)));
        CHECK(has(m, Severity::Warning, "300 bytes behind the block with audio are no block: they are not accounted for"));
        CHECK(count(m, Severity::Warning) == 1);
        CHECK(names(m.layout) == Names{"block", "unaccounted data"});
        CHECK(m.audio_ranges.ranges[0].end() == block.size());
    }
    SECTION("no header within limits.max_scan_without_structure bytes in front of the end: not checked, an info") {
        wvb::BlockSpec big = audio_block();
        big.bitstream_bytes = 400;
        const wvb::Built b = wvb::build_blocks({audio_block(), audio_block(), big});
        ag4::ReaderOptions o = wv_options();
        o.limits.max_scan_without_structure = 300;
        const FileModel m = read(b.bytes, o);
        CHECK(has(m, Severity::Info, "no block header within 300 bytes in front of the tags at the end (or the end of the file): the end of the last block is not checked"));
        CHECK(count(m, Severity::Warning) == 0);
        CHECK(names(m.layout) == Names{"block", "blocks"});
        check_range(m, 0, b.bytes.size());
    }
    SECTION("a last block longer than a piece of the search, its magic on every side of a piece boundary") {
        for (size_t n = 65480; n <= 65560; n += 2) {
            CAPTURE(n);
            wvb::BlockSpec big = audio_block();
            big.bitstream_bytes = n;
            const wvb::Built b = wvb::build_blocks({audio_block(), audio_block(), big});
            const FileModel m = read(b.bytes);
            CHECK(m.diagnostics.entries().empty());
            CHECK(names(m.layout) == Names{"block", "blocks", "block"});
            REQUIRE(m.layout.children.size() == 3);
            CHECK(m.layout.children[2].range.offset == b.block_offsets[2]);
        }
    }
}

TEST_CASE("wavpack reader: a damaged sub-block of the first audio block", "[wavpack-reader]") {
    // 0x0d in front of the damage: 3 channels, mask 7 in a sequence of several blocks
    const wvb::SubBlock info{wvb::kIdChannelInfo, wvb::encode_channel_info(wvb::ChannelInfo{3, 2, 7, 3}), false, std::nullopt};
    const uint64_t info_bytes = wvb::encode_subblock(info).size();
    wvb::BlockSpec b = audio_block();
    b.flags.final_block = false;
    SECTION("a size past the end of the block") {
        b.before = {info, wvb::SubBlock{wvb::kIdDummy, wvb::Bytes(4), false, 5000}};
        const wvb::Bytes f = wvb::build_blocks({b}).bytes;
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "runs past the end of the block"));
        CHECK(has(m, Severity::Warning, "the rest of the block is damaged"));
        CHECK(count(m, Severity::Warning) == 1);
        REQUIRE(m.layout.children.size() == 1);
        const LayoutNode& blk = m.layout.children[0];
        CHECK(names(blk) == Names{"header", "sub-block 0x0d", "damaged"});
        const LayoutNode* d = child(blk, "damaged");
        REQUIRE(d != nullptr);
        CHECK(d->state == Understanding::Damaged);
        CHECK(d->range.offset == 32 + info_bytes);
        CHECK(d->range.end() == f.size());
        // the sub-block in front of the damage is used
        CHECK(m.audio.channels == 3);
        CHECK(m.audio.speaker_mask == 7);
        CHECK(m.audio.sample_rate == 44100);
        CHECK(m.audio.samples == 3000);
        check_range(m, 0, f.size());
    }
    SECTION("the odd bit with 0 words") {
        b.before = {info, wvb::SubBlock{wvb::kIdDummy, wvb::Bytes(1), false, 0}};
        const FileModel m = read(wvb::build_blocks({b}).bytes);
        CHECK(has(m, Severity::Warning, "a sub-block has the odd bit and no data"));
        CHECK(has(m, Severity::Warning, "the rest of the block is damaged"));
        const LayoutNode* d = child(m.layout.children[0], "damaged");
        REQUIRE(d != nullptr);
        CHECK(d->state == Understanding::Damaged);
        CHECK(d->range.offset == 32 + info_bytes);
        CHECK(m.audio.channels == 3);
    }
    SECTION("a sub-block header cut by the end of the block") {
        wvb::BlockSpec c = audio_block();
        c.bitstream_bytes = 0;
        c.before = {sub(wvb::kIdDummy, 4)};
        wvb::Bytes f = wvb::build_block(c);
        f.push_back(static_cast<std::byte>(0x80));   // a large sub-block header of 1 of 4 bytes, inside the ckSize
        f[4] = static_cast<std::byte>(static_cast<uint8_t>(f[4]) + 1);
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "the payload ends inside a sub-block header"));
        CHECK(child(m.layout.children[0], "damaged") != nullptr);
    }
    SECTION("a sub-block that cannot be decoded is a warning and is not used; the others are") {
        wvb::BlockSpec c = audio_block();
        c.flags.rate = 15;
        c.flags.dsd = true;
        c.before = {sub(wvb::kIdChannelInfo, 8), sub(wvb::kIdSampleRate, 5), sub(wvb::kIdMd5, 15), sub(wvb::kIdDsd, 0), sub(wvb::kIdDummy, 4)};
        const FileModel m = read(one(c));
        CHECK(has(m, Severity::Warning, "channel info of 8 bytes"));
        CHECK(has(m, Severity::Warning, "sample rate sub-block of 5 bytes"));
        CHECK(has(m, Severity::Warning, "MD5 sub-block of 15 bytes"));
        CHECK(has(m, Severity::Warning, "the DSD sub-block has no data"));
        CHECK(has(m, Severity::Warning, "the rate index 15 (custom) without a usable sub-block 0x27"));
        CHECK(count(m, Severity::Warning) == 5);
        CHECK(child(m.layout.children[0], "damaged") == nullptr);
        CHECK(m.audio.channels == 2);
        CHECK(m.audio.rate_multiplier == 1);
    }
}

TEST_CASE("wavpack reader: only the first limits.max_scan_without_structure bytes of the first audio block are searched for sub-blocks", "[wavpack-reader]") {
    wvb::BlockSpec b = audio_block();
    b.before = {sub(wvb::kIdDummy, 50), sub(wvb::kIdDummy, 50), sub(wvb::kIdDummy, 50)};   // 3 x 52 bytes, then the bitstream of 42
    const wvb::Bytes f = one(b);
    const uint64_t payload = f.size() - 32;
    REQUIRE(payload == 3 * 52 + 42);
    ag4::ReaderOptions o = wv_options();
    SECTION("a sub-block cut by the bound, not by the block, is no damage: an information") {
        o.limits.max_scan_without_structure = 100;
        const FileModel m = read(f, o);
        CHECK(count(m, Severity::Warning) == 0);
        CHECK(has(m, Severity::Info, "the sub-blocks behind 100 bytes of the block are not read"));
        const LayoutNode& blk = m.layout.children[0];
        CHECK(names(blk) == Names{"header", "sub-block 0x00", "sub-blocks"});
        CHECK(blk.children[2].state == Understanding::Understood);
        CHECK(blk.children[2].range.offset == 32 + 52);
        CHECK(blk.children[2].range.end() == f.size());
        CHECK(m.audio.sample_rate == 44100);
    }
    SECTION("a bound that holds the whole payload reads it all") {
        o.limits.max_scan_without_structure = payload;
        const FileModel m = read(f, o);
        CHECK(m.diagnostics.entries().empty());
        CHECK(names(m.layout.children[0]) == Names{"header", "sub-block 0x00", "sub-block 0x00", "sub-block 0x00", "sub-block 0x0a"});
    }
    SECTION("a bound one byte short of it") {
        o.limits.max_scan_without_structure = payload - 1;
        const FileModel m = read(f, o);
        CHECK(count(m, Severity::Warning) == 0);
        CHECK(has(m, Severity::Info, "are not read"));
    }
    SECTION("a real damage inside the payload is a warning with the default bound") {
        wvb::BlockSpec c = audio_block();
        c.before = {sub(wvb::kIdDummy, 4), wvb::SubBlock{wvb::kIdDummy, wvb::Bytes(4), false, 200}};
        const FileModel m = read(one(c));
        CHECK(has(m, Severity::Warning, "the rest of the block is damaged"));
    }
}

TEST_CASE("wavpack reader: errors", "[wavpack-reader]") {
    SECTION("a first block of version 0x401 or 0x411 (Decision 1), from the reader and from ag4_open") {
        for (const uint32_t version : {0x401u, 0x411u, 0x400u, 0x0u, 0xFFFFu}) {
            CAPTURE(version);
            wvb::BlockSpec b = audio_block();
            b.version = version;
            const wvb::Bytes f = one(b);
            CHECK(status_of(f) == AG4_UNSUPPORTED_FORMAT);
            const Opened o(f);
            CHECK(o.status == AG4_UNSUPPORTED_FORMAT);
            CHECK(o.file == nullptr);
        }
        for (const uint32_t version : {0x402u, 0x410u}) {
            wvb::BlockSpec b = audio_block();
            b.version = version;
            const Opened o(one(b));
            CHECK(o.status == AG4_OK);
        }
    }
    SECTION("an unsupported first block with a good block behind it, and the version of a block behind the first audio block, are judged by the first block only") {
        wvb::BlockSpec bad = audio_block();
        bad.version = 0x411;
        CHECK(status_of(wvb::build_blocks({bad, audio_block()}).bytes) == AG4_UNSUPPORTED_FORMAT);
        wvb::BlockSpec bad_later = audio_block();
        bad_later.version = 0x300;
        CHECK(status_of(wvb::build_blocks({audio_block(), bad_later}).bytes) == 0);
        // an unsupported block directly behind tags at the start
        CHECK(status_of(cat(kId3, one(bad))) == AG4_UNSUPPORTED_FORMAT);
    }
    SECTION("ckSize below 24 is InvalidStructure") {
        for (const int ck : {23, 0, 8}) {
            CAPTURE(ck);
            wvb::BlockSpec b = audio_block();
            b.bitstream_bytes = 0;
            b.block_samples = 0;
            b.ck_delta = ck - 24;   // the block has no sub-blocks: ckSize 24 + delta
            const wvb::Bytes f = one(b);
            CHECK(status_of(f) == AG4_INVALID_STRUCTURE);
            const Opened o(f);
            CHECK(o.status == AG4_INVALID_STRUCTURE);
        }
        wvb::BlockSpec b = audio_block();
        b.bitstream_bytes = 0;
        b.block_samples = 0;
        CHECK(status_of(one(b)) == 0);   // 24 itself is a valid block
    }
    SECTION("the header of the first block is cut: Truncated") {
        const wvb::Bytes f = one(audio_block());
        for (const uint64_t n : {10ull, 20ull, 31ull}) {
            CAPTURE(n);
            CHECK(status_of(slice(f, 0, n)) == AG4_TRUNCATED);
            const Opened o(slice(f, 0, n));
            CHECK(o.status == AG4_TRUNCATED);
        }
        CHECK(status_of(slice(f, 0, 32)) == 0);
    }
    SECTION("a correction file (.wvc): 0x0b and no 0x0a") {
        wvb::BlockSpec b = audio_block();
        b.bitstream_bytes = 0;
        b.correction_bytes = 50;
        const wvb::Bytes f = one(b);
        CHECK(status_of(f) == AG4_UNSUPPORTED_FORMAT);
        CHECK(status_of(f, ag4::ReaderOptions{}) == AG4_UNSUPPORTED_FORMAT);
        const Opened o(f);
        CHECK(o.status == AG4_UNSUPPORTED_FORMAT);
        const Opened o2(f, "wvc");
        CHECK(o2.status == AG4_UNSUPPORTED_FORMAT);
        const ag4::MemorySource s{std::span<const std::byte>(f)};
        CHECK(ag4::probe(s, "wvc", ag4::Limits{}).container == Container::Unknown);
        CHECK(ag4::probe(s, "wv", ag4::Limits{}).container == Container::Unknown);
        // a correction file with a block without audio in front of it is found by the reader
        wvb::Params p;
        CHECK(status_of(wvb::build_blocks({wvb::meta_block(p, 0, true), b}).bytes) == AG4_UNSUPPORTED_FORMAT);
        // 0x0a and 0x0b together (a hybrid file) are a WavPack file
        b.bitstream_bytes = 40;
        b.flags.hybrid = true;
        const wvb::Bytes g = one(b);
        CHECK(status_of(g) == 0);
        const ag4::MemorySource s2{std::span<const std::byte>(g)};
        CHECK(ag4::probe(s2, "wv", ag4::Limits{}).container == Container::WavPack);
    }
    SECTION("no block at all") {
        CHECK(status_of(wvb::Bytes{}) == AG4_UNSUPPORTED_FORMAT);
        CHECK(status_of(wvb::Bytes(5000, std::byte{0})) == AG4_UNSUPPORTED_FORMAT);
        CHECK(status_of(bytes_of({'w', 'v', 'p'})) == AG4_UNSUPPORTED_FORMAT);
        CHECK(status_of(kId3) == AG4_UNSUPPORTED_FORMAT);
    }
}

TEST_CASE("wavpack reader: the correction payload predicate", "[wavpack-reader]") {
    const auto payload = [](std::initializer_list<wvb::SubBlock> subs) {
        wvb::Bytes p;
        for (const wvb::SubBlock& s : subs) p = cat(p, wvb::encode_subblock(s));
        return p;
    };
    const auto judge = [](const wvb::Bytes& p) { return ag4::wavpack_correction_payload(std::span<const std::byte>(p)); };
    CHECK(judge(payload({sub(wvb::kIdCorrection, 20)})));
    CHECK(judge(payload({sub(wvb::kIdDummy, 4), sub(wvb::kIdCorrection, 20)})));
    CHECK(!judge(payload({sub(wvb::kIdBitstream, 20), sub(wvb::kIdCorrection, 20)})));
    CHECK(!judge(payload({sub(wvb::kIdCorrection, 20), sub(wvb::kIdBitstream, 20)})));
    CHECK(!judge(payload({sub(wvb::kIdBitstream, 20)})));
    CHECK(!judge(payload({})));
    CHECK(!judge(payload({sub(wvb::kIdDummy, 4)})));
    // cut inside a later sub-block: judged by those in front of the cut
    wvb::Bytes cut = payload({sub(wvb::kIdCorrection, 20), sub(wvb::kIdBitstream, 40)});
    cut.resize(cut.size() - 10);
    CHECK(judge(cut));
    cut = payload({sub(wvb::kIdBitstream, 20), sub(wvb::kIdCorrection, 40)});
    cut.resize(cut.size() - 10);
    CHECK(!judge(cut));
}

TEST_CASE("wavpack reader: the tags at the end and at the start", "[wavpack-reader]") {
    wvb::Params p;
    SECTION("APEv2 and ID3v1 behind: read as tags, APE before ID3v1 in the fields") {
        p.tags.ape_tag = true;
        p.tags.id3v1 = true;
        const wvb::Built b = wvb::build(p);
        const FileModel m = read(b.bytes);
        REQUIRE(m.tags.size() == 2);
        CHECK(m.tags[0].type == TagType::Ape2);
        CHECK(m.tags[0].position == ag4::TagPosition::End);
        CHECK(m.tags[0].range.offset == b.ape_tag_offset);
        CHECK(m.tags[0].range.length == b.ape_tag_size);
        CHECK(m.tags[1].type == TagType::Id3v1);
        CHECK(m.tags[1].range.offset == b.id3v1_offset);
        CHECK(field(m, ag4::Field::Title) == std::vector<std::string>{"Synthetic"});
        CHECK(field(m, ag4::Field::Artist) == std::vector<std::string>{"Builder"});
        check_range(m, 0, b.tag_start);
        CHECK(count(m, Severity::Warning) == 0);
    }
    SECTION("ID3v2 in front, APE and ID3v1 behind: the field priority") {
        p.tags.front = kId3;
        p.tags.ape_tag = true;
        p.tags.id3v1 = true;
        p.tags.ape_items = {{"Album", "Only Album"}};
        const wvb::Built b = wvb::build(p);
        const FileModel m = read(b.bytes);
        REQUIRE(m.tags.size() == 3);
        CHECK(m.tags[0].position == ag4::TagPosition::Start);
        CHECK(m.tags[0].range.length == kId3.size());
        CHECK(field(m, ag4::Field::Album) == std::vector<std::string>{"Only Album"});
        CHECK(field(m, ag4::Field::Title) == std::vector<std::string>{"Front"});
        CHECK(field(m, ag4::Field::Artist) == std::vector<std::string>{"ID3"});
        check_range(m, kId3.size(), b.tag_start);
        CHECK(m.audio_ranges.ranges[0].offset == kId3.size());
    }
    SECTION("ID3v2 before ID3v1; ID3v1 alone") {
        p.tags.front = kId3;
        p.tags.id3v1 = true;
        CHECK(field(read(wvb::build(p).bytes), ag4::Field::Title) == std::vector<std::string>{"Front"});
        p.tags.front.clear();
        CHECK(field(read(wvb::build(p).bytes), ag4::Field::Title) == std::vector<std::string>{"Synthetic ID3v1"});
    }
    SECTION("APEv1 and an APEv2 footer without a header") {
        p.tags.ape_tag = true;
        p.tags.ape_version = 1000;
        p.tags.ape_header = false;
        const wvb::Built b = wvb::build(p);
        const FileModel m = read(b.bytes);
        REQUIRE(m.tags.size() == 1);
        CHECK(m.tags[0].type == TagType::Ape1);
        check_range(m, 0, b.tag_start);
        p.tags.ape_version = 2000;
        p.tags.ape_header = false;
        const wvb::Built c = wvb::build(p);
        const FileModel n = read(c.bytes);
        REQUIRE(n.tags.size() == 1);
        CHECK(n.tags[0].type == TagType::Ape2);
        check_range(n, 0, c.tag_start);
    }
    SECTION("the tags are found from the file, not from the blocks") {
        p.sequences = 1;
        p.tags.ape_tag = true;
        const wvb::Built b = wvb::build(p);
        const FileModel m = read(b.bytes);
        CHECK(names(m.layout) == Names{"block", "ape"});
    }
    SECTION("the limits") {
        p.tags.front = kId3;
        p.tags.ape_tag = true;
        p.tags.id3v1 = true;
        const wvb::Bytes f = wvb::build(p).bytes;
        ag4::ReaderOptions o = wv_options();
        o.limits.max_tags_per_file = 2;   // ID3v2, APE, ID3v1
        CHECK(status_of(f, o) == AG4_LIMIT_EXCEEDED);
        o.limits.max_tags_per_file = 3;
        CHECK(status_of(f, o) == 0);
        o = wv_options();
        o.limits.max_memory_per_handle = 256;
        CHECK(status_of(f, o) == AG4_LIMIT_EXCEEDED);
    }
}

TEST_CASE("wavpack reader: junk in front of the first block is found by a bounded scan for the extension wv and reported", "[wavpack-reader]") {
    wvb::Params p;
    SECTION("junk without a tag") {
        p.tags.front = wvb::Bytes(100, std::byte{0x00});
        const wvb::Built b = wvb::build(p);
        const FileModel m = read(b.bytes);
        CHECK(names(m.layout).front() == "junk");
        const LayoutNode* j = child(m.layout, "junk");
        REQUIRE(j != nullptr);
        CHECK(j->range.offset == 0);
        CHECK(j->range.length == 100);
        CHECK(j->state == Understanding::Opaque);
        CHECK(has(m, Severity::Warning, "100 bytes in front of the first block are no tag"));
        CHECK(count(m, Severity::Warning) == 1);
        check_range(m, 100, b.tag_start);   // the junk is not audio
        CHECK(m.audio.samples == 3000);
    }
    SECTION("an ID3v2 tag, then junk") {
        p.tags.front = cat(kId3, wvb::Bytes(7, std::byte{0x01}));
        const wvb::Built b = wvb::build(p);
        const FileModel m = read(b.bytes);
        CHECK(names(m.layout).front() == "id3v2");
        CHECK(names(m.layout)[1] == "junk");
        CHECK(child(m.layout, "junk")->range.offset == kId3.size());
        CHECK(child(m.layout, "junk")->range.length == 7);
        CHECK(has(m, Severity::Warning, "7 bytes in front of"));
        check_range(m, kId3.size() + 7, b.tag_start);
        CHECK(m.tags.size() == 1);
    }
    SECTION("the extension: wv in any case, with or without the dot; nothing else") {
        p.tags.front = wvb::Bytes(100, std::byte{0x5A});
        const wvb::Bytes f = wvb::build(p).bytes;
        for (const char* ext : {"wv", "WV", ".wv", ".Wv"}) {
            CAPTURE(ext);
            ag4::ReaderOptions o;
            o.extension_hint = ext;
            CHECK(status_of(f, o) == 0);
        }
        for (const char* ext : {"", "mp3", "wvc", "w", "wav", ".", "wv ", "wvx", "ape"}) {
            CAPTURE(ext);
            ag4::ReaderOptions o;
            o.extension_hint = ext;
            CHECK(status_of(f, o) == AG4_UNSUPPORTED_FORMAT);
        }
        CHECK(ag4::wavpack_extension("wv"));
        CHECK(ag4::wavpack_extension(".WV"));
        CHECK(!ag4::wavpack_extension(""));
        CHECK(!ag4::wavpack_extension("."));
        CHECK(!ag4::wavpack_extension("wvc"));
        CHECK(!ag4::wavpack_extension("..wv"));
        // no junk: the extension does not matter
        ag4::ReaderOptions none;
        CHECK(status_of(wvb::build(wvb::Params{}).bytes, none) == 0);
    }
    SECTION("the bound is limits.max_scan_without_structure bytes of junk, counted from the end of the tags at the start") {
        ag4::ReaderOptions o = wv_options();
        o.limits.max_scan_without_structure = 100;
        p.tags.front = wvb::Bytes(100, std::byte{0x00});
        CHECK(status_of(wvb::build(p).bytes, o) == 0);
        p.tags.front = wvb::Bytes(101, std::byte{0x00});
        CHECK(status_of(wvb::build(p).bytes, o) == AG4_UNSUPPORTED_FORMAT);
        o.limits.max_scan_without_structure = 101;
        CHECK(status_of(wvb::build(p).bytes, o) == 0);
        o.limits.max_scan_without_structure = 10;
        p.tags.front = cat(kId3, wvb::Bytes(10, std::byte{0x00}));
        CHECK(status_of(wvb::build(p).bytes, o) == 0);
    }
    SECTION("junk across the pieces of the scan (64 KiB)") {
        for (const size_t n : {65522u, 65523u, 65530u, 65533u, 65534u, 65535u, 65536u, 65537u, 131072u}) {
            CAPTURE(n);
            p.tags.front = wvb::Bytes(n, std::byte{0x00});
            const wvb::Built b = wvb::build(p);
            const FileModel m = read(b.bytes);
            check_range(m, n, b.tag_start);
            CHECK(child(m.layout, "junk")->range.length == n);
        }
    }
    SECTION("a false magic in the junk (ckSize below 24, a version outside 0x402..0x410) is skipped; a magic at the very end is no block") {
        struct Row {
            uint32_t ck, version;
        };
        for (const Row r : {Row{23, 0x410}, Row{0, 0x410}, Row{24, 0x401}, Row{100, 0x411}, Row{100, 0}, Row{100, 0xFFFF}}) {
            CAPTURE(r.ck, r.version);
            wvb::Bytes front = bytes_of({'x', 'w', 'v', 'p', 'k', static_cast<int>(r.ck & 0xFF), 0, 0, 0, static_cast<int>(r.version & 0xFF), static_cast<int>(r.version >> 8)});
            front = cat(front, wvb::Bytes(60, std::byte{0x01}));
            p.tags.front = front;
            const wvb::Built b = wvb::build(p);
            const FileModel m = read(b.bytes);
            CHECK(child(m.layout, "junk")->range.length == front.size());
            CHECK(has(m, Severity::Warning, std::to_string(front.size()) + " bytes in front of the first block are no tag"));
            check_range(m, front.size(), b.tag_start);
            CHECK(m.audio.samples == 3000);
        }
        // a false magic alone, or at the very end: nothing is found
        CHECK(status_of(bytes_of({'x', 'w', 'v', 'p', 'k', 23, 0, 0, 0, 0x10, 0x04, 0, 0, 0, 0, 0, 0, 0, 0})) == AG4_UNSUPPORTED_FORMAT);
        CHECK(status_of(cat(wvb::Bytes(100, std::byte{0}), bytes_of({'w', 'v', 'p', 'k', 24, 0, 0, 0, 0x10}))) == AG4_UNSUPPORTED_FORMAT);
        CHECK(status_of(cat(wvb::Bytes(100, std::byte{0}), bytes_of({'w', 'v', 'p', 'k', 24, 0, 0, 0, 0x10, 0x04}))) == AG4_TRUNCATED);   // 10 bytes: a candidate, its header is cut
    }
    SECTION("a block directly behind the tags is taken whatever its version, even with a good block further on") {
        wvb::BlockSpec bad = audio_block();
        bad.version = 0x411;
        CHECK(status_of(wvb::build_blocks({bad, audio_block()}).bytes) == AG4_UNSUPPORTED_FORMAT);
        CHECK(status_of(cat(wvb::build_block(bad), wvb::build_block(audio_block()))) == AG4_UNSUPPORTED_FORMAT);
    }
}

TEST_CASE("wavpack reader: junk in front through the probe and ag4_open, with the extension wv only", "[wavpack-reader]") {
    wvb::Params p;
    p.tags.front = wvb::Bytes(1000, std::byte{0x5A});
    p.tags.ape_tag = true;
    const wvb::Built b = wvb::build(p);
    const ag4::MemorySource src{std::span<const std::byte>(b.bytes)};
    SECTION("the probe") {
        for (const char* ext : {"wv", "WV", ".Wv"}) {
            CAPTURE(ext);
            const ag4::FormatInfo f = ag4::probe(src, ext, ag4::Limits{});
            CHECK(f.container == Container::WavPack);
            CHECK(f.codec == Codec::WavPack);
            CHECK(f.confidence == 90);
        }
        for (const char* ext : {"", "mp3", "wvc", "ape", "wav"}) {
            CAPTURE(ext);
            CHECK(ag4::probe(src, ext, ag4::Limits{}).container == Container::Unknown);
        }
        // directly at the start: 100, whatever the extension
        const wvb::Bytes clean = wvb::build(wvb::Params{}).bytes;
        const ag4::MemorySource s2{std::span<const std::byte>(clean)};
        for (const char* ext : {"wv", "", "mp3"}) {
            const ag4::FormatInfo f = ag4::probe(s2, ext, ag4::Limits{});
            CHECK(f.container == Container::WavPack);
            CHECK(f.confidence == 100);
        }
        // behind an ID3v2 tag
        const wvb::Bytes tagged = cat(kId3, clean);
        const ag4::MemorySource s3{std::span<const std::byte>(tagged)};
        CHECK(ag4::probe(s3, "", ag4::Limits{}).confidence == 100);
    }
    SECTION("the probe respects max_scan_without_structure") {
        ag4::Limits l;
        l.max_scan_without_structure = 1000;
        CHECK(ag4::probe(src, "wv", l).container == Container::WavPack);
        l.max_scan_without_structure = 999;
        CHECK(ag4::probe(src, "wv", l).container == Container::Unknown);
    }
    SECTION("find_wavpack_block") {
        CHECK(ag4::find_wavpack_block(src, 0, 1000) == std::optional<uint64_t>(1000));
        CHECK(ag4::find_wavpack_block(src, 0, 999) == std::nullopt);
        CHECK(ag4::find_wavpack_block(src, 5, 995) == std::optional<uint64_t>(1000));
        CHECK(ag4::find_wavpack_block(src, 1001, 5000) == std::optional<uint64_t>(b.block_offsets[1]));   // the next block of the file
        CHECK(ag4::find_wavpack_block(src, b.bytes.size(), 100) == std::nullopt);
        CHECK(ag4::find_wavpack_block(src, 0, UINT64_MAX) == std::optional<uint64_t>(1000));
    }
    SECTION("ag4_open") {
        for (const char* ext : {"wv", "WV", ".Wv"}) {
            CAPTURE(ext);
            const Opened o(b.bytes, ext);
            REQUIRE(o.status == AG4_OK);
            ag4_identity id{};
            id.struct_size = sizeof id;
            REQUIRE(ag4_get_identity(o.file, &id, nullptr) == AG4_OK);
            CHECK(id.container == AG4_CONTAINER_WAVPACK);
            CHECK(id.codec == AG4_CODEC_WAVPACK);
            CHECK(id.version == 0x410);
            CHECK(id.profile == 1);
            ag4_audio_properties a{};
            a.struct_size = sizeof a;
            REQUIRE(ag4_get_audio_properties(o.file, &a, nullptr) == AG4_OK);
            CHECK(a.audio_start == 1000);
            CHECK(a.audio_end == static_cast<int64_t>(b.tag_start));
            CHECK(a.samples == 3000);
            CHECK(a.sample_rate == 44100);
            CHECK(a.channels == 2);
            CHECK(a.bits_per_sample == 16);
            CHECK(a.vbr == 1);
            CHECK(a.samples_exact == 0);
            CHECK(a.rate_multiplier == 0);
        }
        for (const char* ext : {"mp3", "wav", "", "wvc"}) {
            CAPTURE(ext);
            const Opened o(b.bytes, ext);
            CHECK(o.status == AG4_UNSUPPORTED_FORMAT);
        }
    }
}

TEST_CASE("wavpack reader: through ag4_open, the properties, the ranges and the fields", "[wavpack-reader]") {
    SECTION("a file with tags") {
        wvb::Params p;
        p.sample_rate = 96000;
        p.channels = 6;
        p.channel_info_auto = true;
        p.channel_mask = 0x3F;
        p.bits = 24;
        p.tags.front = kId3;
        p.tags.ape_tag = true;
        p.tags.id3v1 = true;
        const wvb::Built b = wvb::build(p);
        const Opened o(b.bytes);
        REQUIRE(o.status == AG4_OK);
        ag4_identity id{};
        id.struct_size = sizeof id;
        REQUIRE(ag4_get_identity(o.file, &id, nullptr) == AG4_OK);
        CHECK(id.container == AG4_CONTAINER_WAVPACK);
        CHECK(id.confidence == 100);
        ag4_audio_properties a{};
        a.struct_size = sizeof a;
        REQUIRE(ag4_get_audio_properties(o.file, &a, nullptr) == AG4_OK);
        CHECK(a.sample_rate == 96000);
        CHECK(a.channels == 6);
        CHECK(a.channel_mode == AG4_CHANNEL_MODE_MULTICHANNEL);
        CHECK(a.speaker_mask == 0x3F);
        CHECK(a.bits_per_sample == 24);
        CHECK(a.samples == 3000);
        CHECK(a.duration_ms == 3000 * 1000 / 96000);
        CHECK(a.audio_start == static_cast<int64_t>(kId3.size()));
        CHECK(a.audio_end == static_cast<int64_t>(b.tag_start));
        int64_t pairs[4] = {};
        int32_t n = 0;
        REQUIRE(ag4_get_audio_ranges(o.file, nullptr, pairs, 2, &n, nullptr) == AG4_OK);
        CHECK(n == 1);
        CHECK(pairs[0] == static_cast<int64_t>(kId3.size()));
        CHECK(pairs[1] == static_cast<int64_t>(b.tag_start - kId3.size()));
        char buf[64] = {};
        int32_t needed = 0;
        REQUIRE(ag4_get_field(o.file, AG4_FIELD_TITLE, buf, sizeof buf, &needed, nullptr) == AG4_OK);
        CHECK(std::string(buf) == "Synthetic");
    }
    SECTION("rate_multiplier of ag4_get_audio_properties") {
        wvb::Params d;
        d.dsd = true;
        d.bits = 8;
        d.dsd_shift = 3;
        const Opened o(wvb::build(d).bytes);
        REQUIRE(o.status == AG4_OK);
        ag4_audio_properties a{};
        a.struct_size = sizeof a;
        REQUIRE(ag4_get_audio_properties(o.file, &a, nullptr) == AG4_OK);
        CHECK(a.rate_multiplier == 8);
        CHECK(a.sample_rate == 352800);
        CHECK(a.bits_per_sample == 0);
        CHECK(a.reserved == 0);
        ag4_identity id{};
        id.struct_size = sizeof id;
        REQUIRE(ag4_get_identity(o.file, &id, nullptr) == AG4_OK);
        CHECK(id.profile == 0x21);
        // a caller of the older struct (80 bytes) gets the older fields only
        ag4_audio_properties old{};
        old.struct_size = 80;
        old.rate_multiplier = -7;
        old.reserved = -7;
        REQUIRE(ag4_get_audio_properties(o.file, &old, nullptr) == AG4_OK);
        CHECK(old.sample_rate == 352800);
        CHECK(old.rate_multiplier == -7);
        CHECK(old.reserved == -7);
    }
    SECTION("0 for a file that is not DSD") {
        const Opened o(wvb::build(wvb::Params{}).bytes);
        REQUIRE(o.status == AG4_OK);
        ag4_audio_properties a{};
        a.struct_size = sizeof a;
        a.rate_multiplier = -1;
        REQUIRE(ag4_get_audio_properties(o.file, &a, nullptr) == AG4_OK);
        CHECK(a.rate_multiplier == 0);
        // also another format: the MPEG audio tests do not set the field, here it is checked for WavPack only
    }
}

TEST_CASE("wavpack reader: a source that is a BlockCache of the caller is used as it is", "[wavpack-reader]") {
    const wvb::Bytes f = wvb::build(wvb::Params{}).bytes;
    const ag4::MemorySource s{std::span<const std::byte>(f)};
    ag4::ReaderOptions o;
    o.source_is_cached = true;
    CHECK(ag4::read_wavpack(s, o).audio.sample_rate == 44100);
}

TEST_CASE("wavpack reader: audio_cut says that a block should reach further than the tags at the end (step 7a, Q6)", "[wavpack]") {
    wvb::Params p;
    p.tags.ape_tag = true;
    CHECK_FALSE(read(wvb::build(p).bytes).audio_cut);
    SECTION("the last block runs past the tag") {
        p.ck_delta_last = 1000;
        CHECK(read(wvb::build(p).bytes).audio_cut);
    }
    SECTION("the header of the last block is cut") {
        p.tags.ape_tag = false;
        const wvb::Built b = wvb::build(p);
        CHECK(read(wvb::Bytes(b.bytes.begin(), b.bytes.begin() + static_cast<std::ptrdiff_t>(b.block_offsets.back() + 10))).audio_cut);
    }
    SECTION("the only block is cut") {
        p.tags.ape_tag = false;
        p.sequences = 1;
        const wvb::Built b = wvb::build(p);
        CHECK(read(wvb::Bytes(b.bytes.begin(), b.bytes.end() - 10)).audio_cut);
    }
    SECTION("data behind the last block is no cut") {
        p.tags.ape_tag = false;
        wvb::Bytes b = wvb::build(p).bytes;
        b.insert(b.end(), 300, std::byte{0});
        CHECK_FALSE(read(b).audio_cut);
    }
}
