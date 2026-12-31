// SPDX-License-Identifier: LGPL-2.1-or-later
// The codec of raw AAC files (src/formats/aac.*) against the digest docs/formats/aac-sources.md and the plan: the ADTS header, the ADIF header, the
// program config element, the walk over the frames with its resynchronisation, the estimate and the search for the first frame.  Files come from the
// builder (tests/support/aac_builder.hpp, checked against the Python reference, ffprobe and mutagen); the expected values are the values the builder
// carries, byte arrays written by hand from the digest and numbers computed by hand, never a recomputation of the codec's logic.
#include "catch2/catch_amalgamated.hpp"

#include "formats/aac.hpp"
#include "support/aac_builder.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace aacb = testsupport::aacb;
using namespace ag4;

namespace {

using Bytes = aacb::Bytes;

std::span<const std::byte> sp(const Bytes& b) { return std::span<const std::byte>(b); }

Bytes bytes_of(std::initializer_list<unsigned> v) {
    Bytes b;
    for (const unsigned x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}

Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const Bytes& p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}

Bytes slice(const Bytes& b, uint64_t at, uint64_t n) { return Bytes(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(at + n)); }
Bytes prefix(const Bytes& b, uint64_t n) { return slice(b, 0, n); }

Bytes text(const std::string& t) {
    Bytes b;
    for (const char c : t) b.push_back(static_cast<std::byte>(c));
    return b;
}

// a source that records what the code under test reads
class Rec final : public ByteSource {
public:
    explicit Rec(const Bytes& d) : d_(d) {}
    uint64_t size() const override { return d_.size(); }
    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
        ++calls;
        if (offset >= d_.size()) return 0;
        const size_t n = static_cast<size_t>(std::min<uint64_t>(dst.size(), d_.size() - offset));
        std::copy_n(d_.begin() + static_cast<std::ptrdiff_t>(offset), n, dst.begin());
        bytes += n;
        max_end = std::max<uint64_t>(max_end, offset + n);
        return n;
    }
    mutable uint64_t calls = 0, bytes = 0, max_end = 0;

private:
    const Bytes& d_;
};

// n frames of the default stream (MPEG-4, LC, 44,100 Hz, stereo; frame length 7 + block_bytes)
Bytes frames_of(unsigned n, size_t block_bytes = 100, uint32_t seed = 1) {
    aacb::Stream s;
    s.frames = n;
    s.block_bytes = {block_bytes};
    s.seed = seed;
    std::vector<aacb::FrameInfo> f;
    return aacb::build_stream(s, f);
}

Bytes junk(size_t n, uint32_t seed = 5) { return aacb::detail::filler(seed, n); }

// the fixed header of the default stream: ID 0 (MPEG-4), profile bits 1 (LC), rate index 4 (44,100 Hz), channel configuration 2
constexpr AdtsFixedHeader kFixed{0, 1, 4, 2};

AdtsWalk walk(const Bytes& d, uint64_t begin, uint64_t end, const AdtsFixedHeader& fixed = kFixed, const AdtsWalkOptions& o = AdtsWalkOptions{}) {
    const MemorySource src(sp(d));
    return walk_adts(src, begin, end, fixed, o);
}
AdtsWalk walk(const Bytes& d) { return walk(d, 0, d.size()); }

std::set<AacIssueKind> kinds_of(const AdtsWalk& w) {
    std::set<AacIssueKind> k;
    for (const AacIssue& i : w.issues) k.insert(i.kind);
    return k;
}

// an ADTS header for a frame of the default stream
Bytes header_len(unsigned length) {
    aacb::Header h;
    h.frame_length = length;
    return aacb::encode_header(h);
}

// the total of the accounting identity: every byte of the region is a counted frame, an ID3v2 tag, a damaged region or the cut frame
void check_accounting(const AdtsWalk& w, uint64_t begin, uint64_t end) {
    if (w.status == AdtsWalkStatus::Complete) CHECK(w.frame_bytes + w.id3v2_bytes + w.damaged_bytes + w.cut_bytes == end - begin);
    uint64_t in_regions = 0;
    for (const AdtsRegion& r : w.regions) in_regions += r.length;
    if (w.regions_dropped == 0) CHECK(in_regions == w.id3v2_bytes + w.damaged_bytes + w.cut_bytes);
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------------------------
// the tables
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("aac: the sampling frequency table (digest)", "[aac]") {
    const uint32_t expected[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
    for (unsigned i = 0; i < 13; ++i) CHECK(aac_sample_rate(i) == expected[i]);
    for (unsigned i = 13; i < 20; ++i) CHECK(aac_sample_rate(i) == 0);
}

TEST_CASE("aac: the channels of a channel configuration (7 is 8 channels, 0 is the PCE)", "[aac]") {
    CHECK(aac_channels_of_configuration(0) == 0);
    for (unsigned c = 1; c <= 6; ++c) CHECK(aac_channels_of_configuration(c) == c);
    CHECK(aac_channels_of_configuration(7) == 8);
    CHECK(aac_channels_of_configuration(8) == 0);
    CHECK(aac_channels_of_configuration(15) == 0);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// the ADTS header
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("aac header: a header written by hand (MPEG-4, LC, 44,100 Hz, stereo, 371 bytes, variable rate)", "[aac]") {
    // FF F1 50 80 2E 7F FC: sync 0xFFF, ID 0, layer 0, protection_absent 1 | profile 1, index 4, private 0, config 2 | length 371, fullness 0x7FF, one block
    const Bytes b = bytes_of({0xFF, 0xF1, 0x50, 0x80, 0x2E, 0x7F, 0xFC});
    const auto h = parse_adts_header(sp(b));
    REQUIRE(h);
    CHECK_FALSE(h->mpeg2);
    CHECK(h->protection_absent);
    CHECK(h->profile_bits == 1);
    CHECK(h->audio_object_type == 2);
    CHECK(h->sampling_frequency_index == 4);
    CHECK(h->sample_rate == 44100);
    CHECK_FALSE(h->private_bit);
    CHECK(h->channel_configuration == 2);
    CHECK(h->channels == 2);
    CHECK_FALSE(h->original_copy);
    CHECK_FALSE(h->home);
    CHECK_FALSE(h->copyright_id_bit);
    CHECK_FALSE(h->copyright_id_start);
    CHECK(h->frame_length == 371);
    CHECK(h->buffer_fullness == 0x7FF);
    CHECK(h->variable_rate);
    CHECK(h->raw_data_blocks == 1);
    CHECK(h->header_length == 7);
    CHECK(h->samples == 1024);
    CHECK(h->fixed() == AdtsFixedHeader{0, 1, 4, 2});
}

TEST_CASE("aac header: a header with every field away from its default (MPEG-2, Main, 48 kHz, 6 channels, CRC, 4 blocks)", "[aac]") {
    // FF F8 0D 80 7D 04 8F: ID 1, protection_absent 0 | profile 0, index 3, private 0, config 6 | length 1000, fullness 0x123, 4 blocks
    const Bytes b = bytes_of({0xFF, 0xF8, 0x0D, 0x80, 0x7D, 0x04, 0x8F});
    const auto h = parse_adts_header(sp(b));
    REQUIRE(h);
    CHECK(h->mpeg2);
    CHECK_FALSE(h->protection_absent);
    CHECK(h->profile_bits == 0);
    CHECK(h->audio_object_type == 1);
    CHECK(h->sampling_frequency_index == 3);
    CHECK(h->sample_rate == 48000);
    CHECK(h->channel_configuration == 6);
    CHECK(h->channels == 6);
    CHECK(h->frame_length == 1000);
    CHECK(h->buffer_fullness == 0x123);
    CHECK_FALSE(h->variable_rate);
    CHECK(h->raw_data_blocks == 4);
    CHECK(h->header_length == 9);
    CHECK(h->samples == 4096);
    CHECK(h->fixed() == AdtsFixedHeader{1, 0, 3, 6});
}

TEST_CASE("aac header: each field alone, at its extremes", "[aac]") {
    // the base: length 9 (valid with the CRC) and everything else 0; then one field at a time (the byte patterns are the digest's bit positions)
    const auto parse = [](unsigned id, unsigned prot, unsigned profile, unsigned sfi, unsigned priv, unsigned cfg, unsigned orig, unsigned home, unsigned cid,
                          unsigned cstart, unsigned length, unsigned fullness, unsigned blocks) {
        aacb::Header h;
        h.id = id;
        h.protection_absent = prot;
        h.profile = profile;
        h.sfi = sfi;
        h.private_bit = priv;
        h.channel_config = cfg;
        h.original = orig;
        h.home = home;
        h.copyright_id = cid;
        h.copyright_start = cstart;
        h.frame_length = length;
        h.fullness = fullness;
        h.blocks_minus_one = blocks;
        return parse_adts_header(sp(aacb::encode_header(h)));
    };
    auto h = parse(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 9, 0, 0);
    REQUIRE(h);
    CHECK_FALSE(h->mpeg2);
    CHECK_FALSE(h->protection_absent);
    CHECK(h->profile_bits == 0);
    CHECK(h->sampling_frequency_index == 0);
    CHECK(h->sample_rate == 96000);
    CHECK_FALSE(h->private_bit);
    CHECK(h->channel_configuration == 0);
    CHECK(h->channels == 0);
    CHECK_FALSE(h->original_copy);
    CHECK_FALSE(h->home);
    CHECK_FALSE(h->copyright_id_bit);
    CHECK_FALSE(h->copyright_id_start);
    CHECK(h->frame_length == 9);
    CHECK(h->buffer_fullness == 0);
    CHECK(h->raw_data_blocks == 1);

    h = parse(1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 9, 0, 0);
    CHECK(h->mpeg2);
    CHECK_FALSE(h->protection_absent);
    h = parse(0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 7, 0, 0);
    CHECK(h->protection_absent);
    CHECK(h->header_length == 7);
    h = parse(0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 9, 0, 0);
    CHECK(h->profile_bits == 3);
    CHECK(h->audio_object_type == 4);
    CHECK(h->sampling_frequency_index == 0);
    h = parse(0, 0, 0, 12, 0, 0, 0, 0, 0, 0, 9, 0, 0);
    CHECK(h->sampling_frequency_index == 12);
    CHECK(h->sample_rate == 7350);
    CHECK(h->profile_bits == 0);
    h = parse(0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 9, 0, 0);
    CHECK(h->private_bit);
    CHECK(h->channel_configuration == 0);
    h = parse(0, 0, 0, 0, 0, 7, 0, 0, 0, 0, 9, 0, 0);
    CHECK(h->channel_configuration == 7);
    CHECK(h->channels == 8);
    CHECK_FALSE(h->private_bit);
    CHECK_FALSE(h->original_copy);
    h = parse(0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 9, 0, 0);
    CHECK(h->channel_configuration == 1);
    h = parse(0, 0, 0, 0, 0, 4, 0, 0, 0, 0, 9, 0, 0);
    CHECK(h->channel_configuration == 4);
    h = parse(0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 9, 0, 0);
    CHECK(h->original_copy);
    CHECK_FALSE(h->home);
    CHECK(h->channel_configuration == 0);
    h = parse(0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 9, 0, 0);
    CHECK(h->home);
    CHECK_FALSE(h->original_copy);
    h = parse(0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 9, 0, 0);
    CHECK(h->copyright_id_bit);
    CHECK_FALSE(h->copyright_id_start);
    h = parse(0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 9, 0, 0);
    CHECK(h->copyright_id_start);
    CHECK_FALSE(h->copyright_id_bit);
    h = parse(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x1FFF, 0, 0);
    CHECK(h->frame_length == 8191);
    h = parse(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x1000, 0, 0);
    CHECK(h->frame_length == 4096);
    h = parse(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x0100, 0, 0);
    CHECK(h->frame_length == 256);
    h = parse(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 9, 0x7FF, 0);
    CHECK(h->buffer_fullness == 0x7FF);
    CHECK(h->variable_rate);
    CHECK(h->frame_length == 9);
    h = parse(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 9, 0x7FE, 0);
    CHECK(h->buffer_fullness == 0x7FE);
    CHECK_FALSE(h->variable_rate);
    h = parse(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 9, 1, 0);
    CHECK(h->buffer_fullness == 1);
    h = parse(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 9, 0x400, 0);
    CHECK(h->buffer_fullness == 0x400);
    CHECK_FALSE(h->variable_rate);
    for (unsigned blocks = 0; blocks < 4; ++blocks) {
        h = parse(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 9, 0, blocks);
        CHECK(h->raw_data_blocks == blocks + 1);
        CHECK(h->samples == (blocks + 1) * 1024);
    }
}

TEST_CASE("aac header: every sampling frequency index and channel configuration", "[aac]") {
    const uint32_t rates[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
    for (unsigned sfi = 0; sfi < 13; ++sfi) {
        aacb::Header h;
        h.sfi = sfi;
        h.frame_length = 50;
        const auto p = parse_adts_header(sp(aacb::encode_header(h)));
        REQUIRE(p);
        CHECK(p->sampling_frequency_index == sfi);
        CHECK(p->sample_rate == rates[sfi]);
    }
    const uint32_t channels[8] = {0, 1, 2, 3, 4, 5, 6, 8};
    for (unsigned cfg = 0; cfg < 8; ++cfg) {
        aacb::Header h;
        h.channel_config = cfg;
        h.frame_length = 50;
        const auto p = parse_adts_header(sp(aacb::encode_header(h)));
        REQUIRE(p);
        CHECK(p->channel_configuration == cfg);
        CHECK(p->channels == channels[cfg]);
    }
}

TEST_CASE("aac header: what is no frame", "[aac]") {
    aacb::Header ok;
    ok.frame_length = 100;
    REQUIRE(parse_adts_header(sp(aacb::encode_header(ok))));
    // the reserved sampling frequency indices 13 to 15
    for (unsigned sfi = 13; sfi < 16; ++sfi) {
        aacb::Header h = ok;
        h.sfi = sfi;
        CHECK_FALSE(parse_adts_header(sp(aacb::encode_header(h))));
    }
    // a layer other than 00, each bit alone and together
    for (unsigned layer = 1; layer < 4; ++layer) {
        aacb::Header h = ok;
        h.layer = layer;
        CHECK_FALSE(parse_adts_header(sp(aacb::encode_header(h))));
    }
    // a sync word that is not 0xFFF: the low nibble of the first two bytes, each bit of the 12
    for (unsigned bit = 0; bit < 12; ++bit) {
        Bytes b = aacb::encode_header(ok);
        const size_t byte = bit / 8;
        b[byte] = static_cast<std::byte>(static_cast<unsigned>(b[byte]) ^ (0x80u >> (bit % 8)));
        CHECK_FALSE(parse_adts_header(sp(b)));
    }
    // a frame length below the header length: 7 without the CRC, 9 with
    for (unsigned length = 0; length < 7; ++length) {
        aacb::Header h = ok;
        h.frame_length = length;
        CHECK_FALSE(parse_adts_header(sp(aacb::encode_header(h))));
        h.protection_absent = 0;
        CHECK_FALSE(parse_adts_header(sp(aacb::encode_header(h))));
    }
    aacb::Header h = ok;
    h.frame_length = 7;
    CHECK(parse_adts_header(sp(aacb::encode_header(h))));   // the shortest frame
    h.protection_absent = 0;
    CHECK_FALSE(parse_adts_header(sp(aacb::encode_header(h))));   // 7 < 9
    h.frame_length = 8;
    CHECK_FALSE(parse_adts_header(sp(aacb::encode_header(h))));
    h.frame_length = 9;
    CHECK(parse_adts_header(sp(aacb::encode_header(h))));         // the shortest frame with a CRC
    // fewer than 7 bytes
    const Bytes full = aacb::encode_header(ok);
    for (size_t n = 0; n < 7; ++n) CHECK_FALSE(parse_adts_header(sp(prefix(full, n))));
    CHECK(parse_adts_header(sp(full)));
    // more bytes are ignored
    CHECK(parse_adts_header(sp(cat({full, junk(50)}))));
}

TEST_CASE("aac header: the fixed header compares ID, profile, rate index and channel configuration only", "[aac]") {
    aacb::Header a;
    a.frame_length = 100;
    const auto base = parse_adts_header(sp(aacb::encode_header(a)));
    REQUIRE(base);
    const auto fixed_of = [](aacb::Header h) { return parse_adts_header(sp(aacb::encode_header(h)))->fixed(); };
    const AdtsFixedHeader f = base->fixed();
    // not part of it
    aacb::Header h = a;
    h.protection_absent = 0;
    CHECK(fixed_of(h) == f);
    h = a;
    h.private_bit = 1;
    CHECK(fixed_of(h) == f);
    h = a;
    h.original = h.home = h.copyright_id = h.copyright_start = 1;
    CHECK(fixed_of(h) == f);
    h = a;
    h.fullness = 0x7FF;
    h.blocks_minus_one = 3;
    h.frame_length = 500;
    CHECK(fixed_of(h) == f);
    // part of it
    h = a;
    h.id = 1;
    CHECK_FALSE(fixed_of(h) == f);
    h = a;
    h.profile = 0;
    CHECK_FALSE(fixed_of(h) == f);
    h = a;
    h.sfi = 3;
    CHECK_FALSE(fixed_of(h) == f);
    h = a;
    h.channel_config = 1;
    CHECK_FALSE(fixed_of(h) == f);
}

TEST_CASE("aac header: the first frame of every builder example agrees with the builder's expected values", "[aac]") {
    size_t checked = 0;
    aacb::for_each_example([&](const std::string& name, const aacb::Params& p) {
        const aacb::Built b = aacb::build(p);
        if (b.e.container != "adts") return;
        INFO(name);
        const auto h = parse_adts_header(sp(slice(b.bytes, b.e.first_frame, 9)));
        REQUIRE(h);
        CHECK(h->sample_rate == b.e.sample_rate);
        CHECK(h->channel_configuration == b.e.channel_config);
        if (b.e.channel_config != 0) CHECK(h->channels == b.e.channels);
        CHECK(h->audio_object_type == b.e.profile);
        CHECK(h->mpeg2 == (b.e.mpeg_version == "MPEG-2"));
        CHECK(h->protection_absent == !b.e.crc);
        CHECK(h->header_length == (b.e.crc ? 9u : 7u));
        CHECK(h->frame_length == b.frame_lengths[0]);
        ++checked;
    });
    CHECK(checked > 60);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// the program config element
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

// the PCE written by the builder at the start of a raw data block (id_syn_ele 5 first): the span the ADTS function reads
Bytes block_with(const aacb::Pce& p) {
    aacb::BitWriter w;
    w.w(5, 3);
    aacb::write_pce(w, p, 0);
    return w.bytes();
}

AacPceParse parse_block(const Bytes& b) { return parse_adts_raw_block_pce(sp(b)); }

}  // namespace

TEST_CASE("aac pce: a stereo PCE written by hand (the digest's widths)", "[aac]") {
    // id_syn_ele 101 | tag 0000, object type 01, index 0100, 1 front 0001, side 0000, back 0000, LFE 00, data 000, coupling 0000, 3 mixdown flags 000,
    // front element: pair 1, tag 0000 -> 39 bits, with the 3 bits in front 42, aligned to 48 | comment length 0
    const Bytes b = bytes_of({0xA0, 0xA0, 0x80, 0x00, 0x04, 0x00, 0x00});
    const AacPceParse r = parse_block(b);
    REQUIRE(r.fault == AacFault::None);
    CHECK(r.pce.instance_tag == 0);
    CHECK(r.pce.object_type == 1);
    CHECK(r.pce.sampling_frequency_index == 4);
    REQUIRE(r.pce.front.size() == 1);
    CHECK(r.pce.front[0].cpe);
    CHECK(r.pce.front[0].tag == 0);
    CHECK(r.pce.side.empty());
    CHECK(r.pce.back.empty());
    CHECK(r.pce.lfe.empty());
    CHECK(r.pce.assoc_data.empty());
    CHECK(r.pce.coupling.empty());
    CHECK_FALSE(r.pce.mono_mixdown);
    CHECK_FALSE(r.pce.stereo_mixdown);
    CHECK_FALSE(r.pce.matrix_mixdown);
    CHECK(r.pce.comment.empty());
    CHECK(r.pce.channels == 2);
}

TEST_CASE("aac pce: the alignment counts from the start of the raw data block, not from the PCE", "[aac]") {
    // with a comment "A": 3 + 39 bits = 42, aligned from the block start to 48, then 01 41.  Counted from the PCE (39 -> 40) the length would be read
    // one byte earlier.
    aacb::Pce p = aacb::pce_stereo();
    p.comment = "A";
    const Bytes b = bytes_of({0xA0, 0xA0, 0x80, 0x00, 0x04, 0x00, 0x01, 0x41});
    REQUIRE(block_with(p) == b);
    const AacPceParse r = parse_block(b);
    REQUIRE(r.fault == AacFault::None);
    CHECK(r.pce.comment == "A");
    CHECK(r.pce.channels == 2);
}

TEST_CASE("aac pce: the cases of the builder (mono, stereo, 5.1, 7.1, mixdowns, comment, associated data, coupling)", "[aac]") {
    {
        const AacPceParse r = parse_block(block_with(aacb::pce_mono(11)));
        REQUIRE(r.fault == AacFault::None);
        CHECK(r.pce.sampling_frequency_index == 11);
        CHECK(r.pce.channels == 1);
        REQUIRE(r.pce.front.size() == 1);
        CHECK_FALSE(r.pce.front[0].cpe);
    }
    {
        const AacPceParse r = parse_block(block_with(aacb::pce_51(3)));
        REQUIRE(r.fault == AacFault::None);
        CHECK(r.pce.sampling_frequency_index == 3);
        CHECK(r.pce.object_type == 1);
        REQUIRE(r.pce.front.size() == 2);
        CHECK_FALSE(r.pce.front[0].cpe);
        CHECK(r.pce.front[1].cpe);
        CHECK(r.pce.front[0].tag == 0);
        CHECK(r.pce.front[1].tag == 1);
        CHECK(r.pce.side.empty());
        REQUIRE(r.pce.back.size() == 1);
        CHECK(r.pce.back[0].cpe);
        CHECK(r.pce.back[0].tag == 2);
        REQUIRE(r.pce.lfe.size() == 1);
        CHECK(r.pce.lfe[0] == 0);
        CHECK(r.pce.channels == 6);
    }
    {
        aacb::Pce p;   // three front elements (centre, two pairs: 5 channels), a side pair (2), a back pair (2), an LFE (1): 10 channels
        p.front = {false, true, true};
        p.side = {true};
        p.back = {true};
        p.lfe = 1;
        const AacPceParse r = parse_block(block_with(p));
        REQUIRE(r.fault == AacFault::None);
        CHECK(r.pce.front.size() == 3);
        CHECK(r.pce.side.size() == 1);
        CHECK(r.pce.back.size() == 1);
        CHECK(r.pce.channels == 10);
    }
    {
        aacb::Pce p = aacb::pce_51();
        p.tag = 9;
        p.object_type = 3;
        p.mono_mixdown = 3;
        p.stereo_mixdown = 5;
        p.matrix_mixdown = 5;   // index 2, pseudo surround 1
        p.assoc = 2;
        p.coupling = 3;
        p.lfe = 2;
        p.comment = "synthetic comment";
        const AacPceParse r = parse_block(block_with(p));
        REQUIRE(r.fault == AacFault::None);
        CHECK(r.pce.instance_tag == 9);
        CHECK(r.pce.object_type == 3);
        REQUIRE(r.pce.mono_mixdown);
        CHECK(*r.pce.mono_mixdown == 3);
        REQUIRE(r.pce.stereo_mixdown);
        CHECK(*r.pce.stereo_mixdown == 5);
        REQUIRE(r.pce.matrix_mixdown);
        CHECK(*r.pce.matrix_mixdown == 2);
        CHECK(r.pce.pseudo_surround);
        CHECK(r.pce.lfe.size() == 2);
        CHECK(r.pce.lfe[1] == 1);
        REQUIRE(r.pce.assoc_data.size() == 2);
        CHECK(r.pce.assoc_data[1] == 1);
        REQUIRE(r.pce.coupling.size() == 3);
        CHECK_FALSE(r.pce.coupling[0].cpe);
        CHECK(r.pce.coupling[1].cpe);
        CHECK(r.pce.coupling[1].tag == 1);
        CHECK(r.pce.coupling[2].tag == 2);
        CHECK(r.pce.comment == "synthetic comment");
        CHECK(r.pce.channels == 7);   // 5.1 with one more LFE
    }
    {
        // each mixdown alone: the other flags stay 0
        aacb::Pce p = aacb::pce_stereo();
        p.mono_mixdown = 15;
        AacPceParse r = parse_block(block_with(p));
        REQUIRE(r.fault == AacFault::None);
        CHECK(r.pce.mono_mixdown == 15);
        CHECK_FALSE(r.pce.stereo_mixdown);
        CHECK_FALSE(r.pce.matrix_mixdown);
        p = aacb::pce_stereo();
        p.stereo_mixdown = 15;
        r = parse_block(block_with(p));
        REQUIRE(r.fault == AacFault::None);
        CHECK_FALSE(r.pce.mono_mixdown);
        CHECK(r.pce.stereo_mixdown == 15);
        CHECK_FALSE(r.pce.matrix_mixdown);
        CHECK(r.pce.channels == 2);
        p = aacb::pce_stereo();
        p.matrix_mixdown = 7;
        r = parse_block(block_with(p));
        REQUIRE(r.fault == AacFault::None);
        CHECK_FALSE(r.pce.mono_mixdown);
        CHECK_FALSE(r.pce.stereo_mixdown);
        CHECK(r.pce.matrix_mixdown == 3);
        CHECK(r.pce.pseudo_surround);
        p.matrix_mixdown = 6;
        r = parse_block(block_with(p));
        CHECK(r.pce.matrix_mixdown == 3);
        CHECK_FALSE(r.pce.pseudo_surround);
    }
}

TEST_CASE("aac pce: the largest PCE (every count at its maximum, every mixdown, a 255-byte comment) fits kAdifMaxHeaderSize / 16", "[aac]") {
    aacb::Pce p;
    p.front.assign(15, true);
    p.side.assign(15, true);
    p.back.assign(15, false);
    p.lfe = 3;
    p.assoc = 7;
    p.coupling = 15;
    p.mono_mixdown = 15;
    p.stereo_mixdown = 15;
    p.matrix_mixdown = 7;
    p.comment = std::string(255, 'c');
    const Bytes b = block_with(p);
    CHECK(b.size() <= 306 + 1);
    const AacPceParse r = parse_block(b);
    REQUIRE(r.fault == AacFault::None);
    CHECK(r.pce.front.size() == 15);
    CHECK(r.pce.side.size() == 15);
    CHECK(r.pce.back.size() == 15);
    CHECK(r.pce.lfe.size() == 3);
    CHECK(r.pce.assoc_data.size() == 7);
    CHECK(r.pce.coupling.size() == 15);
    CHECK(r.pce.comment.size() == 255);
    CHECK(r.pce.channels == 15 * 2 + 15 * 2 + 15 + 3);
    // 16 of them in an ADIF header stay below the documented maximum
    aacb::Adif a;
    a.pces.assign(16, p);
    const Bytes h = aacb::build_adif_header(a);
    CHECK(h.size() <= kAdifMaxHeaderSize);
    const AdifParse ap = parse_adif_header(sp(h));
    REQUIRE(ap.fault == AacFault::None);
    CHECK(ap.header.pce_count == 16);
    CHECK(ap.header.header_size == h.size());
}

TEST_CASE("aac pce: a PCE cut at every byte is Truncated and never reads past the bytes", "[aac]") {
    aacb::Pce p = aacb::pce_51();
    p.mono_mixdown = 3;
    p.matrix_mixdown = 5;
    p.assoc = 2;
    p.coupling = 3;
    p.comment = "synthetic comment";
    const Bytes full = block_with(p);
    REQUIRE(parse_block(full).fault == AacFault::None);
    for (size_t n = 0; n < full.size(); ++n) {
        const Bytes cut = prefix(full, n);   // an exact-size vector: a read past it is caught by the checks of the debug library
        const AacPceParse r = parse_block(cut);
        INFO("cut at " << n);
        CHECK(r.fault == AacFault::Truncated);
        CHECK(r.pce.channels == 0);   // the channels of a PCE that did not end stay 0
    }
    // a longer block than the PCE needs is fine
    CHECK(parse_block(cat({full, junk(40)})).fault == AacFault::None);
}

TEST_CASE("aac pce: an element other than the PCE is NotPce, an empty block is Truncated", "[aac]") {
    for (unsigned id = 0; id < 8; ++id) {
        if (id == 5) continue;
        const Bytes b = cat({bytes_of({id << 5}), junk(20)});
        CHECK(parse_block(b).fault == AacFault::NotPce);
    }
    CHECK(parse_block(Bytes{}).fault == AacFault::Truncated);
    CHECK(parse_block(bytes_of({0xA0})).fault == AacFault::Truncated);   // id 5 and nothing behind
}

TEST_CASE("aac pce: the first raw data block of the builder's PCE streams", "[aac]") {
    size_t seen = 0;
    aacb::for_each_example([&](const std::string& name, const aacb::Params& p) {
        const aacb::Built b = aacb::build(p);
        if (b.e.container != "adts" || b.e.channel_config != 0) return;
        INFO(name);
        const auto h = parse_adts_header(sp(slice(b.bytes, b.e.first_frame, 9)));
        REQUIRE(h);
        const Bytes block = slice(b.bytes, b.e.first_frame + h->header_length, h->frame_length - h->header_length);
        const AacPceParse r = parse_block(block);
        const auto& d = b.e.diagnostics;
        const auto has = [&](const char* k) { return std::find(d.begin(), d.end(), k) != d.end(); };
        if (has("pce_truncated")) CHECK(r.fault == AacFault::Truncated);
        else if (has("pce_missing") || has("pce_multi_block")) CHECK(r.fault == AacFault::NotPce);
        else {
            CHECK(r.fault == AacFault::None);
            CHECK(r.pce.channels == b.e.channels);
        }
        ++seen;
    });
    CHECK(seen >= 8);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// the ADIF header
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("aac adif: a header written by hand (CBR, 128,000 bit/s, one stereo PCE)", "[aac]") {
    // ADIF | copyright 0, original 0, home 0, bitstream_type 0 | bit rate 128000 (23 bits) | 0 = one PCE | buffer fullness 0x12345 | the PCE aligned
    // from the start of the header | 17 bytes in all
    const Bytes b = bytes_of({'A', 'D', 'I', 'F', 0x00, 0x3E, 0x80, 0x00, 0x24, 0x68, 0xA0, 0xA0, 0x80, 0x00, 0x04, 0x00, 0x00});
    const AdifParse r = parse_adif_header(sp(b));
    REQUIRE(r.fault == AacFault::None);
    const AdifHeader& h = r.header;
    CHECK_FALSE(h.copyright_id_present);
    CHECK_FALSE(h.original_copy);
    CHECK_FALSE(h.home);
    CHECK(h.bitstream_type == 0);
    CHECK_FALSE(h.variable_rate());
    CHECK(h.bit_rate == 128000);
    CHECK(h.pce_count == 1);
    REQUIRE(h.buffer_fullness.size() == 1);
    CHECK(h.buffer_fullness[0] == 0x12345);
    REQUIRE(h.pces.size() == 1);
    CHECK(h.pces[0].channels == 2);
    CHECK(h.pces[0].sampling_frequency_index == 4);
    CHECK(h.header_size == 17);
}

TEST_CASE("aac adif: the flag bits, the 23-bit rate and the copyright id", "[aac]") {
    aacb::Adif a;
    a.vbr = true;
    a.original = true;
    a.home = true;
    a.bit_rate = 0x7FFFFF;
    a.pces = {aacb::pce_stereo()};
    AdifParse r = parse_adif_header(sp(aacb::build_adif_header(a)));
    REQUIRE(r.fault == AacFault::None);
    CHECK(r.header.original_copy);
    CHECK(r.header.home);
    CHECK(r.header.variable_rate());
    CHECK(r.header.bitstream_type == 1);
    CHECK(r.header.bit_rate == 0x7FFFFF);
    CHECK(r.header.buffer_fullness.empty());   // none for variable rate
    CHECK(r.header.header_size == 14);          // 63 bits + the PCE 39 = 102, aligned 104, comment length 8 -> 112 bits

    a = aacb::Adif{};
    a.original = true;
    r = parse_adif_header(sp(aacb::build_adif_header(a)));
    CHECK(r.header.original_copy);
    CHECK_FALSE(r.header.home);
    a = aacb::Adif{};
    a.home = true;
    r = parse_adif_header(sp(aacb::build_adif_header(a)));
    CHECK_FALSE(r.header.original_copy);
    CHECK(r.header.home);

    a = aacb::Adif{};
    a.copyright_id_present = true;
    r = parse_adif_header(sp(aacb::build_adif_header(a)));
    REQUIRE(r.fault == AacFault::None);
    CHECK(r.header.copyright_id_present);
    const uint8_t id[9] = {'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I'};
    for (size_t i = 0; i < 9; ++i) CHECK(r.header.copyright_id[i] == id[i]);
    CHECK(r.header.bit_rate == 128000);
    CHECK(r.header.header_size == 26);   // 63 + 72 + 20 = 155, the PCE 39 -> 194, aligned 200, comment length -> 208 bits

    a = aacb::Adif{};
    a.bit_rate = 0;
    r = parse_adif_header(sp(aacb::build_adif_header(a)));
    REQUIRE(r.fault == AacFault::None);
    CHECK(r.header.bit_rate == 0);   // unknown, not an error
}

TEST_CASE("aac adif: several PCEs, each with its own buffer fullness for constant rate", "[aac]") {
    aacb::Adif a;
    a.pces = {aacb::pce_51(3), aacb::pce_stereo(), aacb::pce_mono(11)};
    a.buffer_fullness = 0xABCDE;
    AdifParse r = parse_adif_header(sp(aacb::build_adif_header(a)));
    REQUIRE(r.fault == AacFault::None);
    CHECK(r.header.pce_count == 3);
    REQUIRE(r.header.pces.size() == 3);
    REQUIRE(r.header.buffer_fullness.size() == 3);
    for (const uint32_t f : r.header.buffer_fullness) CHECK(f == 0xABCDE);
    CHECK(r.header.pces[0].channels == 6);
    CHECK(r.header.pces[0].sampling_frequency_index == 3);
    CHECK(r.header.pces[1].channels == 2);
    CHECK(r.header.pces[2].channels == 1);
    CHECK(r.header.pces[2].sampling_frequency_index == 11);
    a.vbr = true;
    r = parse_adif_header(sp(aacb::build_adif_header(a)));
    REQUIRE(r.fault == AacFault::None);
    CHECK(r.header.pces.size() == 3);
    CHECK(r.header.buffer_fullness.empty());
    CHECK(r.header.pces[2].channels == 1);
    a = aacb::Adif{};
    a.pces.assign(16, aacb::pce_stereo());
    r = parse_adif_header(sp(aacb::build_adif_header(a)));
    REQUIRE(r.fault == AacFault::None);
    CHECK(r.header.pce_count == 16);
    CHECK(r.header.pces.size() == 16);
}

TEST_CASE("aac adif: the builder's examples", "[aac]") {
    size_t seen = 0;
    aacb::for_each_example([&](const std::string& name, const aacb::Params& p) {
        const aacb::Built b = aacb::build(p);
        if (b.e.container != "adif") return;
        INFO(name);
        const AdifParse r = parse_adif_header(sp(slice(b.bytes, b.e.first_frame, b.bytes.size() - b.e.first_frame)));
        REQUIRE(r.fault == AacFault::None);
        CHECK(r.header.copyright_id_present == b.e.copyright_id);
        CHECK(r.header.bitstream_type == b.e.bitstream_type);
        CHECK(r.header.bit_rate == b.e.adif_bit_rate);
        CHECK(r.header.pce_count == b.e.pce_count);
        CHECK(r.header.header_size == b.e.adif_header_size);
        REQUIRE(!r.header.pces.empty());
        CHECK(r.header.pces[0].channels == b.e.channels);
        CHECK(aac_sample_rate(r.header.pces[0].sampling_frequency_index) == b.e.sample_rate);
        CHECK(r.header.pces[0].object_type + 1u == b.e.profile);
        ++seen;
    });
    CHECK(seen == 7);
}

TEST_CASE("aac adif: a header cut at every byte is Truncated, the whole header is not", "[aac]") {
    aacb::Adif a;
    a.copyright_id_present = true;
    aacb::Pce pc = aacb::pce_51(7);
    pc.comment = "adif comment";
    pc.matrix_mixdown = 2;
    a.pces = {pc, aacb::pce_stereo(), aacb::pce_mono()};
    for (const bool vbr : {false, true}) {
        a.vbr = vbr;
        const Bytes full = aacb::build_adif_header(a);
        const AdifParse whole = parse_adif_header(sp(full));
        REQUIRE(whole.fault == AacFault::None);
        CHECK(whole.header.header_size == full.size());
        for (size_t n = 0; n < full.size(); ++n) {
            const AdifParse r = parse_adif_header(sp(prefix(full, n)));
            INFO("cut at " << n << (vbr ? " (vbr)" : " (cbr)"));
            CHECK(r.fault == AacFault::Truncated);
        }
        // a header cut inside the last PCE keeps the fields read so far: the two PCEs before it and the (partial) third
        const AdifParse part = parse_adif_header(sp(prefix(full, full.size() - 1)));
        CHECK(part.header.pce_count == 3);
        CHECK(part.header.pces.size() == 3);
        CHECK(part.header.pces[0].channels == 6);
        CHECK(part.header.pces[0].comment == "adif comment");
        CHECK(part.header.pces[2].channels == 0);   // not finished
        // bytes behind the header are ignored
        const AdifParse more = parse_adif_header(sp(cat({full, junk(300)})));
        CHECK(more.fault == AacFault::None);
        CHECK(more.header.header_size == full.size());
    }
}

TEST_CASE("aac adif: the magic", "[aac]") {
    const Bytes good = aacb::build_adif_header(aacb::Adif{});
    CHECK(parse_adif_header(sp(good)).fault == AacFault::None);
    // a wrong magic, each byte alone
    for (size_t i = 0; i < 4; ++i) {
        Bytes b = good;
        b[i] = static_cast<std::byte>(static_cast<unsigned>(b[i]) ^ 0x20);
        CHECK(parse_adif_header(sp(b)).fault == AacFault::BadMagic);
        // a cut file with a wrong prefix is still a wrong magic
        CHECK(parse_adif_header(sp(prefix(b, i + 1))).fault == AacFault::BadMagic);
    }
    // a prefix that matches so far is cut
    for (size_t n = 0; n < 4; ++n) CHECK(parse_adif_header(sp(prefix(good, n))).fault == AacFault::Truncated);
    CHECK(parse_adif_header(std::span<const std::byte>()).fault == AacFault::Truncated);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// the walk
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("aac walk: a clean stream", "[aac]") {
    const Bytes d = frames_of(8);   // 8 frames of 107 bytes
    const AdtsWalk w = walk(d);
    CHECK(w.status == AdtsWalkStatus::Complete);
    CHECK(w.frames == 8);
    CHECK(w.blocks == 8);
    CHECK(w.samples == 8192);
    CHECK(w.frame_bytes == 856);
    CHECK_FALSE(w.variable_rate);
    CHECK(w.has_frames);
    CHECK(w.first_frame == 0);
    CHECK(w.frames_end == 856);
    CHECK(w.id3v2_bytes == 0);
    CHECK(w.damaged_bytes == 0);
    CHECK(w.cut_bytes == 0);
    CHECK(w.scanned == 0);
    CHECK(w.regions.empty());
    CHECK(w.issues.empty());
    check_accounting(w, 0, d.size());
}

TEST_CASE("aac walk: a region that does not begin at 0 and ends before the source does", "[aac]") {
    const Bytes d = cat({junk(30), frames_of(6), junk(30)});
    const Rec rec(d);
    const AdtsWalk w = walk_adts(rec, 30, 30 + 6 * 107, kFixed, AdtsWalkOptions{});
    CHECK(w.frames == 6);
    CHECK(w.first_frame == 30);
    CHECK(w.frames_end == 30 + 642);
    CHECK(w.regions.empty());
    CHECK(rec.max_end <= 30 + 642);   // nothing behind the region is read
    // an end behind the source is clipped to it
    const Rec rec2(d);
    const AdtsWalk w2 = walk_adts(rec2, 30, d.size() + 1000, kFixed, AdtsWalkOptions{});
    CHECK(w2.frames == 6);
    CHECK(w2.damaged_bytes == 30);
    // an empty region, and a begin behind the end
    CHECK(walk(d, 30, 30).frames == 0);
    CHECK(walk(d, 100, 50).frames == 0);
    CHECK(walk(d, d.size(), d.size()).frames == 0);
    CHECK_FALSE(walk(d, 30, 30).has_frames);
}

TEST_CASE("aac walk: frames of different lengths, blocks and CRC are hopped by frame_length", "[aac]") {
    aacb::Stream s;
    s.frames = 12;
    s.block_bytes = {60, 100, 150, 31, 400};
    s.blocks = {1, 2, 3, 4, 1};
    s.crc = true;
    std::vector<aacb::FrameInfo> f;
    const Bytes d = aacb::build_stream(s, f);
    const AdtsWalk w = walk(d);
    REQUIRE(w.frames == 12);
    uint64_t blocks = 0, bytes = 0;
    for (const auto& fi : f) {
        blocks += fi.blocks;
        bytes += fi.length;
    }
    CHECK(w.blocks == blocks);
    CHECK(w.samples == blocks * 1024);
    CHECK(w.frame_bytes == bytes);
    CHECK(bytes == d.size());
    CHECK(w.issues.empty());
}

TEST_CASE("aac walk: the shortest frame (7 bytes) and the longest (8191)", "[aac]") {
    const Bytes tiny = frames_of(6, 0);   // 6 frames of 7 bytes: a header and no payload
    REQUIRE(tiny.size() == 42);
    const AdtsWalk a = walk(tiny);
    CHECK(a.frames == 6);
    CHECK(a.frame_bytes == 42);
    const Bytes big = frames_of(4, 8191 - 7);
    REQUIRE(big.size() == 4 * 8191);
    const AdtsWalk b = walk(big);
    CHECK(b.frames == 4);
    CHECK(b.frame_bytes == 4 * 8191);
    CHECK(b.issues.empty());
}

TEST_CASE("aac walk: the buffer fullness 0x7FF in any one counted frame says variable rate", "[aac]") {
    aacb::Stream s;
    s.frames = 8;
    s.vbr_only_frame = 5;
    std::vector<aacb::FrameInfo> f;
    CHECK(walk(aacb::build_stream(s, f)).variable_rate);
    s.vbr_only_frame = 0;
    CHECK(walk(aacb::build_stream(s, f)).variable_rate);
    s.vbr_only_frame = 7;
    CHECK(walk(aacb::build_stream(s, f)).variable_rate);
    s.vbr_only_frame.reset();
    s.fullness = 0x7FE;
    CHECK_FALSE(walk(aacb::build_stream(s, f)).variable_rate);
    s.fullness = 0;
    CHECK_FALSE(walk(aacb::build_stream(s, f)).variable_rate);
    // a 0x7FF frame of another stream is not counted
    aacb::Stream other;
    other.frames = 2;
    other.sfi = 3;
    other.vbr = true;
    const Bytes d = cat({frames_of(4), aacb::build_stream(other, f)});
    const AdtsWalk w = walk(d);
    CHECK(w.frames == 4);
    CHECK_FALSE(w.variable_rate);
}

TEST_CASE("aac walk: junk between frames is a damaged region, reported at its position", "[aac]") {
    const Bytes d = cat({frames_of(3), junk(13), frames_of(2, 100, 2)});
    const AdtsWalk w = walk(d);
    CHECK(w.status == AdtsWalkStatus::Complete);
    CHECK(w.frames == 5);
    CHECK(w.samples == 5120);
    CHECK(w.damaged_bytes == 13);
    REQUIRE(w.regions.size() == 1);
    CHECK(w.regions[0].kind == AdtsRegionKind::Damaged);
    CHECK(w.regions[0].offset == 321);
    CHECK(w.regions[0].length == 13);
    REQUIRE(w.issues.size() == 1);
    CHECK(w.issues[0].kind == AacIssueKind::DamagedRegion);
    CHECK(w.issues[0].severity == Severity::Warning);
    CHECK(w.issues[0].position == 321);
    CHECK(w.first_frame == 0);
    CHECK(w.frames_end == d.size());
    CHECK(w.scanned == 13);   // positions 322 .. 334 are examined, the frame at 334 is the last
    check_accounting(w, 0, d.size());
    // two gaps
    const Bytes e = cat({frames_of(2), junk(20), frames_of(2, 100, 2), junk(1), frames_of(3, 100, 3)});
    const AdtsWalk v = walk(e);
    CHECK(v.frames == 7);
    CHECK(v.damaged_bytes == 21);
    REQUIRE(v.regions.size() == 2);
    CHECK(v.regions[0].offset == 214);
    CHECK(v.regions[0].length == 20);
    CHECK(v.regions[1].offset == 214 + 20 + 214);
    CHECK(v.regions[1].length == 1);
    check_accounting(v, 0, e.size());
}

TEST_CASE("aac walk: a sync pattern in the junk is a frame only if a frame or the end follows", "[aac]") {
    // 5 junk bytes, a header of the stream with length 40 (its end at 5 + 40 = 45 lies in the junk), junk up to 55, then the real frames
    const Bytes lone = cat({junk(5), header_len(40), junk(43), frames_of(2, 100, 2)});   // 5 + 7 + 43 = 55
    {
        const Bytes d = cat({frames_of(2), lone});
        const AdtsWalk w = walk(d);
        CHECK(w.frames == 4);
        CHECK(w.damaged_bytes == 55);
        REQUIRE(w.regions.size() == 1);
        CHECK(w.regions[0].offset == 214);
        CHECK(w.regions[0].length == 55);
    }
    // the same header with length 50: its end (5 + 50 = 55) is where a real frame starts: it is a frame, 5 bytes of junk in front
    {
        const Bytes d = cat({frames_of(2), junk(5), header_len(50), junk(43), frames_of(2, 100, 2)});
        const AdtsWalk w = walk(d);
        CHECK(w.frames == 5);
        CHECK(w.damaged_bytes == 5);
        CHECK(w.frame_bytes == 4 * 107 + 50);
        REQUIRE(w.regions.size() == 1);
        CHECK(w.regions[0].length == 5);
    }
    // a candidate that ends exactly at the end of the region is a frame
    {
        const Bytes d = cat({frames_of(2), junk(10), frames_of(1, 100, 2)});
        const AdtsWalk w = walk(d);
        CHECK(w.frames == 3);
        CHECK(w.damaged_bytes == 10);
        CHECK(w.frames_end == d.size());
        CHECK(w.cut_bytes == 0);
    }
    // one byte more behind it and it is no frame: nothing follows it and it does not end at the end
    {
        const Bytes d = cat({frames_of(2), junk(10), frames_of(1, 100, 2), junk(1)});
        const AdtsWalk w = walk(d);
        CHECK(w.frames == 2);
        CHECK(w.damaged_bytes == 10 + 107 + 1);
        REQUIRE(w.regions.size() == 1);
        CHECK(w.regions[0].offset == 214);
        CHECK(w.regions[0].length == 118);
        CHECK(w.frames_end == 214);
    }
    // a candidate followed by a valid header with another fixed header is not confirmed (the next frame has to be of the stream)
    {
        aacb::Stream other;
        other.frames = 2;
        other.sfi = 3;
        other.seed = 4;
        std::vector<aacb::FrameInfo> f;
        const Bytes d = cat({frames_of(2), junk(10), frames_of(1, 100, 2), aacb::build_stream(other, f)});
        const AdtsWalk w = walk(d);
        CHECK(w.frames == 2);
        CHECK(w.frames_end == 214);
    }
}

TEST_CASE("aac walk: bytes at the end that are no frame", "[aac]") {
    const Bytes d = cat({frames_of(3), junk(20)});
    const AdtsWalk w = walk(d);
    CHECK(w.frames == 3);
    CHECK(w.damaged_bytes == 20);
    REQUIRE(w.regions.size() == 1);
    CHECK(w.regions[0].kind == AdtsRegionKind::Damaged);
    CHECK(w.regions[0].offset == 321);
    CHECK(w.regions[0].length == 20);
    CHECK(kinds_of(w) == std::set<AacIssueKind>{AacIssueKind::DamagedRegion});
    CHECK(w.frames_end == 321);
    // fewer than 7 bytes: too few for a header (1, 6), and 7 to 9 bytes of junk
    for (const size_t n : {1u, 6u, 7u, 8u, 9u, 10u}) {
        const Bytes e = cat({frames_of(3), junk(n)});
        const AdtsWalk v = walk(e);
        INFO("trailing " << n);
        CHECK(v.frames == 3);
        CHECK(v.damaged_bytes == n);
        CHECK(v.cut_bytes == 0);
        CHECK(kinds_of(v) == std::set<AacIssueKind>{AacIssueKind::DamagedRegion});
    }
    // a stream of nothing but junk
    const AdtsWalk none = walk(junk(500));
    CHECK(none.frames == 0);
    CHECK_FALSE(none.has_frames);
    CHECK(none.damaged_bytes == 500);
}

TEST_CASE("aac walk: a last frame that the region cuts is a warning and not counted", "[aac]") {
    for (const size_t keep : {40u, 7u, 8u, 106u}) {
        const Bytes whole = frames_of(4);
        const Bytes d = prefix(whole, 3 * 107 + keep);
        const AdtsWalk w = walk(d);
        INFO("keep " << keep);
        CHECK(w.frames == 3);
        CHECK(w.samples == 3072);
        CHECK(w.cut_bytes == keep);
        CHECK(w.damaged_bytes == 0);
        REQUIRE(w.regions.size() == 1);
        CHECK(w.regions[0].kind == AdtsRegionKind::Cut);
        CHECK(w.regions[0].offset == 321);
        CHECK(w.regions[0].length == keep);
        REQUIRE(w.issues.size() == 1);
        CHECK(w.issues[0].kind == AacIssueKind::CutFrame);
        CHECK(w.issues[0].severity == Severity::Warning);
        CHECK(w.issues[0].position == 321);
        CHECK(w.frames_end == 321);
        check_accounting(w, 0, d.size());
    }
    // inside the header (fewer than 7 bytes): damaged
    for (size_t keep = 1; keep < 7; ++keep) {
        const Bytes d = prefix(frames_of(4), 3 * 107 + keep);
        const AdtsWalk w = walk(d);
        INFO("keep " << keep);
        CHECK(w.frames == 3);
        CHECK(w.cut_bytes == 0);
        CHECK(w.damaged_bytes == keep);
        CHECK(kinds_of(w) == std::set<AacIssueKind>{AacIssueKind::DamagedRegion});
    }
    // a cut first frame: nothing is counted
    const AdtsWalk one = walk(prefix(frames_of(4), 50));
    CHECK(one.frames == 0);
    CHECK(one.cut_bytes == 50);
    CHECK_FALSE(one.has_frames);
}

TEST_CASE("aac walk: a frame length that runs past the region in the middle of the stream", "[aac]") {
    Bytes d = frames_of(6);
    // the third frame (at 214) says 8191 bytes: it runs past the region, the frames behind it are found by the search
    const Bytes bad = header_len(8191);
    std::copy(bad.begin(), bad.end(), d.begin() + 214);
    const AdtsWalk w = walk(d);
    CHECK(w.frames == 5);
    CHECK(w.damaged_bytes == 107);
    CHECK(w.cut_bytes == 0);
    CHECK(kinds_of(w) == std::set<AacIssueKind>{AacIssueKind::CutFrame, AacIssueKind::DamagedRegion});
    REQUIRE(w.regions.size() == 1);
    CHECK(w.regions[0].kind == AdtsRegionKind::Damaged);
    CHECK(w.regions[0].offset == 214);
    CHECK(w.regions[0].length == 107);
    check_accounting(w, 0, d.size());
    // a frame length that is too short: the hop lands in the payload, the search finds the next frame
    Bytes e = frames_of(6);
    const Bytes shorter = header_len(50);
    std::copy(shorter.begin(), shorter.end(), e.begin() + 214);
    const AdtsWalk v = walk(e);
    // the third frame is taken with its length of 50 (a frame that follows a frame is not confirmed), the 57 bytes behind it are the damaged region
    CHECK(v.frames == 6);
    CHECK(v.frame_bytes == 5 * 107 + 50);
    CHECK(v.damaged_bytes == 57);
    CHECK(kinds_of(v) == std::set<AacIssueKind>{AacIssueKind::DamagedRegion});
    check_accounting(v, 0, e.size());
}

TEST_CASE("aac walk: a frame with another fixed header is no frame of the stream", "[aac]") {
    aacb::Stream other;
    other.frames = 3;
    other.sfi = 3;   // 48 kHz
    other.seed = 4;
    std::vector<aacb::FrameInfo> f;
    const Bytes b = aacb::build_stream(other, f);
    const Bytes d = cat({frames_of(2), b, frames_of(3, 100, 6)});
    const AdtsWalk w = walk(d);
    CHECK(w.frames == 5);
    CHECK(w.damaged_bytes == b.size());
    CHECK(kinds_of(w) == std::set<AacIssueKind>{AacIssueKind::FixedHeaderChange, AacIssueKind::DamagedRegion});
    for (const AacIssue& i : w.issues) {
        CHECK(i.severity == Severity::Warning);
        CHECK(i.position == 214);
    }
    REQUIRE(w.regions.size() == 1);
    CHECK(w.regions[0].offset == 214);
    CHECK(w.regions[0].length == b.size());
    // the other kinds of change, each alone
    const auto change = [&](auto set) {
        aacb::Stream s;
        s.frames = 3;
        s.seed = 4;
        set(s);
        const Bytes x = aacb::build_stream(s, f);
        return walk(cat({frames_of(2), x, frames_of(3, 100, 6)}));
    };
    CHECK(change([](aacb::Stream& s) { s.id = 1; }).damaged_bytes == 3 * 107);
    CHECK(change([](aacb::Stream& s) { s.profile = 0; }).damaged_bytes == 3 * 107);
    CHECK(change([](aacb::Stream& s) { s.channel_config = 1; }).damaged_bytes == 3 * 107);
    CHECK(change([](aacb::Stream& s) { s.sfi = 5; }).damaged_bytes == 3 * 107);
    // not a change: the CRC, the private bit, the original and home bits, the copyright bits, the block count
    CHECK(change([](aacb::Stream& s) { s.crc = true; }).damaged_bytes == 0);
    CHECK(change([](aacb::Stream& s) { s.private_bit = true; }).damaged_bytes == 0);
    CHECK(change([](aacb::Stream& s) { s.original = s.home = s.copyright_id = s.copyright_start = true; }).damaged_bytes == 0);
    CHECK(change([](aacb::Stream& s) { s.blocks = {3}; }).damaged_bytes == 0);
    // the same frames with the other stream in the middle, then the first again (A B A)
    const Bytes aba = cat({frames_of(4), b, frames_of(4, 100, 7)});
    const AdtsWalk v = walk(aba);
    CHECK(v.frames == 8);
}

TEST_CASE("aac walk: an ID3v2 tag between two frames is an information and a region, not a frame and not damage", "[aac]") {
    const auto tag = [](int version, size_t padding, bool footer = false) { return aacb::build_tag(aacb::TagSpec::id3v2(version, padding, footer)); };
    for (const int version : {2, 3, 4}) {
        const Bytes t = tag(version, 20);
        const Bytes d = cat({frames_of(3), t, frames_of(2, 100, 2)});
        const AdtsWalk w = walk(d);
        INFO("ID3v2." << version);
        CHECK(w.frames == 5);
        CHECK(w.id3v2_bytes == t.size());
        CHECK(w.damaged_bytes == 0);
        REQUIRE(w.regions.size() == 1);
        CHECK(w.regions[0].kind == AdtsRegionKind::Id3v2);
        CHECK(w.regions[0].offset == 321);
        CHECK(w.regions[0].length == t.size());
        REQUIRE(w.issues.size() == 1);
        CHECK(w.issues[0].kind == AacIssueKind::Id3v2Inside);
        CHECK(w.issues[0].severity == Severity::Info);
        CHECK(w.issues[0].position == 321);
        CHECK(w.frame_bytes == 5 * 107);   // the tag's bytes are not counted
        CHECK(w.samples == 5 * 1024);
        check_accounting(w, 0, d.size());
    }
    // the footer of a 2.4 tag belongs to it
    {
        const Bytes t = tag(4, 0, true);
        const AdtsWalk w = walk(cat({frames_of(3), t, frames_of(2, 100, 2)}));
        CHECK(w.frames == 5);
        CHECK(w.id3v2_bytes == t.size());
        CHECK(w.damaged_bytes == 0);
    }
    // two tags in a row, and a tag right at the start of the region
    {
        const Bytes t = tag(3, 5), u = tag(4, 0);
        const AdtsWalk w = walk(cat({t, frames_of(2), t, u, frames_of(2, 100, 2), u}));
        CHECK(w.frames == 4);
        CHECK(w.id3v2_bytes == 2 * t.size() + 2 * u.size());
        CHECK(w.regions.size() == 4);
        CHECK(w.damaged_bytes == 0);
        CHECK(w.first_frame == t.size());
    }
    // junk in front of a tag: the tag ends the gap
    {
        const Bytes t = tag(3, 0);
        const AdtsWalk w = walk(cat({frames_of(3), junk(9), t, frames_of(2, 100, 2)}));
        CHECK(w.frames == 5);
        CHECK(w.damaged_bytes == 9);
        CHECK(w.id3v2_bytes == t.size());
        REQUIRE(w.regions.size() == 2);
        CHECK(w.regions[0].kind == AdtsRegionKind::Damaged);
        CHECK(w.regions[0].offset == 321);
        CHECK(w.regions[0].length == 9);
        CHECK(w.regions[1].kind == AdtsRegionKind::Id3v2);
        CHECK(w.regions[1].offset == 330);
    }
    // a tag at the very end of the region
    {
        const Bytes t = tag(4, 0);
        const AdtsWalk w = walk(cat({frames_of(3), t}));
        CHECK(w.frames == 3);
        CHECK(w.id3v2_bytes == t.size());
        CHECK(w.damaged_bytes == 0);
    }
    // not a tag: a size that runs past the region, a size byte of 0x80 or more, a version of 1 or 5, a revision of 0xFF; the 10 bytes are damaged
    const auto header_only = [](unsigned major, unsigned rev, unsigned s0, unsigned s1, unsigned s2, unsigned s3) {
        return bytes_of({'I', 'D', '3', major, rev, 0, s0, s1, s2, s3});
    };
    const std::vector<Bytes> bad = {header_only(3, 0, 0x7F, 0x7F, 0x7F, 0x7F), header_only(3, 0, 0x80, 0, 0, 0), header_only(3, 0, 0, 0x80, 0, 0),
                                     header_only(3, 0, 0, 0, 0x80, 0), header_only(3, 0, 0, 0, 0, 0x80), header_only(1, 0, 0, 0, 0, 0),
                                     header_only(5, 0, 0, 0, 0, 0), header_only(3, 0xFF, 0, 0, 0, 0)};
    for (const Bytes& h : bad) {
        const AdtsWalk w = walk(cat({frames_of(3), h, frames_of(2, 100, 2)}));
        CHECK(w.frames == 5);
        CHECK(w.id3v2_bytes == 0);
        CHECK(w.damaged_bytes == 10);
        CHECK(kinds_of(w) == std::set<AacIssueKind>{AacIssueKind::DamagedRegion});
    }
    // the magic is "ID3" (a valid size and 5 bytes of room behind "ID4" and "IE3" do not make a tag)
    for (const Bytes& h : {bytes_of({'I', 'D', '4', 3, 0, 0, 0, 0, 0, 5}), bytes_of({'I', 'E', '3', 3, 0, 0, 0, 0, 0, 5}), bytes_of({'H', 'D', '3', 3, 0, 0, 0, 0, 0, 5})}) {
        const AdtsWalk w = walk(cat({frames_of(3), h, frames_of(2, 100, 2)}));
        CHECK(w.id3v2_bytes == 0);
        CHECK(w.damaged_bytes == 10);
    }
    // a tag header cut by the end of the region (3 to 9 of its 10 bytes): damaged, no tag
    for (size_t n = 3; n <= 9; ++n) {
        const Bytes h = prefix(bytes_of({'I', 'D', '3', 3, 0, 0, 0, 0, 0, 5}), n);
        const AdtsWalk w = walk(cat({frames_of(3), h}));
        INFO("header cut after " << n);
        CHECK(w.frames == 3);
        CHECK(w.id3v2_bytes == 0);
        CHECK(w.damaged_bytes == n);
    }
    // a tag in the gap that ends exactly at the end of the region (and one that is a byte too long for it)
    {
        const Bytes t = tag(4, 0);
        const AdtsWalk w = walk(cat({frames_of(3), junk(9), t}));
        CHECK(w.frames == 3);
        CHECK(w.damaged_bytes == 9);
        CHECK(w.id3v2_bytes == t.size());
        const Bytes cut = prefix(cat({frames_of(3), junk(9), t}), 321 + 9 + t.size() - 1);
        const AdtsWalk v = walk(cut);
        CHECK(v.id3v2_bytes == 0);
        CHECK(v.damaged_bytes == 9 + t.size() - 1);
    }
    // a tag whose size is one byte too large for the region is no tag; the exact size is one
    {
        Bytes t = tag(3, 0);
        const Bytes ok = cat({frames_of(2), t});
        CHECK(walk(ok).id3v2_bytes == t.size());
        CHECK(walk(prefix(ok, ok.size() - 1)).id3v2_bytes == 0);
    }
}

TEST_CASE("aac walk: the search is bounded per gap and in all", "[aac]") {
    // the gap: 40 junk bytes then frames.  Positions 322.. of the gap that starts at 214 are examined up to the frame at 254: 40 of them.
    const Bytes d = cat({frames_of(2), junk(40), frames_of(2, 100, 2)});
    AdtsWalkOptions o;
    o.max_gap_scan = 40;
    AdtsWalkOptions o39 = o;
    o39.max_gap_scan = 39;
    const AdtsWalk ok = walk(d, 0, d.size(), kFixed, o);
    CHECK(ok.status == AdtsWalkStatus::Complete);
    CHECK(ok.frames == 4);
    CHECK(ok.scanned == 40);
    const AdtsWalk limit = walk(d, 0, d.size(), kFixed, o39);
    CHECK(limit.status == AdtsWalkStatus::GapTooLong);
    CHECK(limit.stopped_at == 214);
    CHECK(limit.frames == 2);
    CHECK(limit.scanned == 39);
    CHECK(kinds_of(limit).count(AacIssueKind::SearchLimit) == 1);
    // junk to the end of the region: it takes max_gap_scan positions as well
    const Bytes tail = cat({frames_of(2), junk(60)});
    o.max_gap_scan = 59;
    CHECK(walk(tail, 0, tail.size(), kFixed, o).status == AdtsWalkStatus::Complete);   // 59 positions after the first junk byte
    o.max_gap_scan = 58;
    CHECK(walk(tail, 0, tail.size(), kFixed, o).status == AdtsWalkStatus::GapTooLong);
    // the total: two gaps of 30 together exceed 59
    const Bytes two = cat({frames_of(2), junk(30), frames_of(2, 100, 2), junk(30), frames_of(2, 100, 3)});
    AdtsWalkOptions t;
    t.max_scan_total = 60;
    const AdtsWalk fine = walk(two, 0, two.size(), kFixed, t);
    CHECK(fine.status == AdtsWalkStatus::Complete);
    CHECK(fine.frames == 6);
    CHECK(fine.scanned == 60);
    t.max_scan_total = 59;
    const AdtsWalk over = walk(two, 0, two.size(), kFixed, t);
    CHECK(over.status == AdtsWalkStatus::ScanBudgetExceeded);
    CHECK(over.stopped_at == 214 + 30 + 214);
    CHECK(over.frames == 4);
    CHECK(over.scanned == 30 + 29);
    CHECK(kinds_of(over).count(AacIssueKind::SearchLimit) == 1);
    // the work stays what the options say, the numbers are the limits' (a default Limits maps to the options)
    const AdtsWalkOptions from = AdtsWalkOptions::from(Limits{});
    CHECK(from.max_gap_scan == Limits{}.max_scan_without_structure);
    CHECK(from.max_scan_total == Limits{}.max_scan_bytes_per_analysis);
    Limits small;
    small.max_scan_without_structure = 1234;
    small.max_scan_bytes_per_analysis = 56789;
    CHECK(AdtsWalkOptions::from(small).max_gap_scan == 1234);
    CHECK(AdtsWalkOptions::from(small).max_scan_total == 56789);
}

TEST_CASE("aac walk: linear work, blocks and not bytes", "[aac]") {
    // 3,000 frames (321 KB): the walk reads in blocks of 64 KiB
    {
        const Bytes d = frames_of(3000);
        const Rec rec(d);
        const AdtsWalk w = walk_adts(rec, 0, d.size(), kFixed, AdtsWalkOptions{});
        CHECK(w.frames == 3000);
        CHECK(rec.calls <= 8);
        CHECK(rec.bytes <= d.size() + 2 * 64 * 1024);
    }
    // 300 KB of 0xFF: every position is a candidate; the work stays linear and within the options, with few reads
    {
        const Bytes d(300 * 1024, std::byte{0xFF});
        const Rec rec(d);
        const AdtsWalk w = walk_adts(rec, 0, d.size(), kFixed, AdtsWalkOptions{});
        CHECK(w.frames == 0);
        CHECK(w.damaged_bytes == d.size());
        CHECK(w.scanned == d.size() - 1);
        CHECK(rec.bytes <= 2 * d.size());
        CHECK(rec.calls <= 40);
        AdtsWalkOptions o;
        o.max_gap_scan = 1000;
        const Rec rec2(d);
        const AdtsWalk lim = walk_adts(rec2, 0, d.size(), kFixed, o);
        CHECK(lim.status == AdtsWalkStatus::GapTooLong);
        CHECK(lim.scanned == 1000);
        CHECK(rec2.bytes <= 64 * 1024 + 64);   // nothing is read behind the budget but the block it lies in
    }
    // sync-looking bytes everywhere: a valid header of the stream at every 7th byte (length 7), but no frame is confirmed...: they are all frames
    {
        Bytes d;
        for (int i = 0; i < 20000; ++i) d = cat({d, header_len(7)});
        const AdtsWalk w = walk(d);
        CHECK(w.frames == 20000);
        CHECK(w.frame_bytes == 140000);
    }
    // the issues and regions that are kept are limited; the rest is counted
    {
        Bytes d;
        for (int i = 0; i < 30; ++i) d = cat({d, frames_of(2, 100, 1u + static_cast<uint32_t>(i)), junk(8, static_cast<uint32_t>(i) + 100)});
        d = cat({d, frames_of(2)});
        AdtsWalkOptions o;
        o.max_regions = 10;
        o.max_issues = 7;
        const AdtsWalk w = walk(d, 0, d.size(), kFixed, o);
        CHECK(w.frames == 62);
        CHECK(w.regions.size() == 10);
        CHECK(w.regions_dropped == 20);
        CHECK(w.issues.size() == 7);
        CHECK(w.issues_dropped == 23);
        CHECK(w.damaged_bytes == 240);   // the counts do not depend on the limits of the lists
    }
}

TEST_CASE("aac walk: the builder's examples agree with the builder's expected values", "[aac]") {
    size_t seen = 0;
    aacb::for_each_example([&](const std::string& name, const aacb::Params& p) {
        const aacb::Built b = aacb::build(p);
        const aacb::Expected& e = b.e;
        if (e.container != "adts") return;
        INFO(name);
        const uint64_t begin = e.first_frame;
        const auto first = parse_adts_header(sp(slice(b.bytes, begin, 9)));
        REQUIRE(first);
        const Rec rec(b.bytes);
        const AdtsWalk w = walk_adts(rec, begin, e.audio_end, first->fixed(), AdtsWalkOptions{});
        CHECK(w.status == AdtsWalkStatus::Complete);
        CHECK(w.frames == e.frames);
        CHECK(w.samples == e.samples);
        CHECK(w.variable_rate == e.vbr);
        REQUIRE(!b.frame_offsets.empty());
        CHECK(w.first_frame == b.frame_offsets.front());
        CHECK(w.frames_end == b.frame_offsets.back() + b.frame_lengths.back());
        uint64_t bytes = 0;
        for (const uint64_t l : b.frame_lengths) bytes += l;
        CHECK(w.frame_bytes == bytes);
        CHECK(rec.max_end <= e.audio_end);
        check_accounting(w, begin, e.audio_end);
        // the ID3v2 tags between the frames
        std::vector<std::pair<uint64_t, uint64_t>> tags, found;
        for (const aacb::TagInfo& t : e.id3v2_inside) tags.emplace_back(t.offset, t.size);
        for (const AdtsRegion& r : w.regions)
            if (r.kind == AdtsRegionKind::Id3v2) found.emplace_back(r.offset, r.length);
        CHECK(found == tags);
        // the categories of the diagnostics
        const auto has = [&](const char* k) { return std::find(e.diagnostics.begin(), e.diagnostics.end(), k) != e.diagnostics.end(); };
        const std::set<AacIssueKind> k = kinds_of(w);
        CHECK((k.count(AacIssueKind::Id3v2Inside) == 1) == has("id3v2_inside"));
        CHECK((k.count(AacIssueKind::FixedHeaderChange) == 1) == has("fixed_header_change"));
        CHECK((k.count(AacIssueKind::CutFrame) == 1) == has("cut_frame"));
        CHECK((k.count(AacIssueKind::DamagedRegion) == 1) == has("damaged"));
        CHECK(k.count(AacIssueKind::SearchLimit) == 0);
        ++seen;
    });
    CHECK(seen > 70);
}

TEST_CASE("aac walk: a stream cut at every byte position", "[aac]") {
    aacb::Stream s;
    s.frames = 4;
    s.block_bytes = {20};   // 27-byte frames
    std::vector<aacb::FrameInfo> f;
    const Bytes full = aacb::build_stream(s, f);
    REQUIRE(full.size() == 108);
    for (size_t n = 0; n <= full.size(); ++n) {
        const Bytes d = prefix(full, n);   // an exact-size vector
        const Rec rec(d);
        const AdtsWalk w = walk_adts(rec, 0, d.size(), kFixed, AdtsWalkOptions{});
        INFO("cut at " << n);
        const uint64_t whole = n / 27, tail = n % 27;
        CHECK(w.frames == whole);
        CHECK(w.samples == whole * 1024);
        CHECK(w.frame_bytes == whole * 27);
        CHECK(w.status == AdtsWalkStatus::Complete);
        CHECK(w.cut_bytes == (tail >= 7 ? tail : 0));
        CHECK(w.damaged_bytes == (tail > 0 && tail < 7 ? tail : 0));
        CHECK(rec.max_end <= n);
        check_accounting(w, 0, n);
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// the estimate
// ---------------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("aac estimate: the average of the first frames applied to the size of the range", "[aac]") {
    // 12 frames of constant length 107: the estimate is exact
    {
        const Bytes d = frames_of(12);
        const MemorySource src(sp(d));
        const AdtsEstimate e = estimate_adts_samples(src, 0, d.size(), kFixed);
        REQUIRE(e.ok);
        CHECK(e.frames == 12);
        CHECK(e.bytes == 12 * 107);
        CHECK(e.blocks == 12);
        CHECK(e.samples == 12 * 1024);
    }
    // frames of 67, 107, 157, 38 and 407 bytes with 1, 2, 3, 4 and 1 blocks: 10 frames sampled out of 12 of the range?  All 12 are sampled (100 at most).
    {
        aacb::Stream s;
        s.frames = 12;
        s.block_bytes = {60, 100, 150, 31, 400};
        s.blocks = {1, 2, 3, 4, 1};
        std::vector<aacb::FrameInfo> f;
        const Bytes d = aacb::build_stream(s, f);
        // by hand: the block payloads cycle over the blocks, not over the frames; the builder gives the frame lengths
        uint64_t bytes = 0, blocks = 0;
        for (const auto& fi : f) {
            bytes += fi.length;
            blocks += fi.blocks;
        }
        const MemorySource src(sp(d));
        const AdtsEstimate e = estimate_adts_samples(src, 0, d.size(), kFixed);
        REQUIRE(e.ok);
        CHECK(e.frames == 12);
        CHECK(e.bytes == bytes);
        CHECK(e.blocks == blocks);
        CHECK(e.samples == (d.size() * blocks * 1024) / bytes);   // the whole range was sampled: floor(size * samples / bytes) with size == bytes
        CHECK(e.samples == blocks * 1024);
        // a larger range of unknown audio behind the sampled frames: 10 times the size
        const AdtsEstimate g = estimate_adts_samples(src, 0, d.size(), kFixed, 12);
        CHECK(g.samples == blocks * 1024);
    }
    // only the first 100 frames are looked at; the range is the whole stream (300 frames of 107, then 100 frames of 207 bytes)
    {
        const Bytes d = cat({frames_of(300), frames_of(100, 200, 2)});
        const MemorySource src(sp(d));
        const AdtsEstimate e = estimate_adts_samples(src, 0, d.size(), kFixed);
        REQUIRE(e.ok);
        CHECK(e.frames == 100);
        CHECK(e.bytes == 100 * 107);
        // floor(size * 100 * 1024 / (100 * 107)): size = 300 * 107 + 100 * 207 = 52800
        CHECK(e.samples == (52800ull * 100 * 1024) / (100 * 107));
        CHECK(e.samples == 505300);   // 52800 * 1024 / 107 = 54,067,200 / 107 = 505,300 and 100/107
        // a different number of frames to look at
        const AdtsEstimate one = estimate_adts_samples(src, 0, d.size(), kFixed, 1);
        CHECK(one.frames == 1);
        CHECK(one.samples == (52800ull * 1024) / 107);
    }
    // the sampled frames stop at the first position that is no frame of the stream
    {
        const Bytes d = cat({frames_of(3), junk(30), frames_of(10, 100, 2)});
        const MemorySource src(sp(d));
        const AdtsEstimate e = estimate_adts_samples(src, 0, d.size(), kFixed);
        REQUIRE(e.ok);
        CHECK(e.frames == 3);
        CHECK(e.samples == (d.size() * 3ull * 1024) / (3 * 107));
    }
    // a frame that runs past the end of the range is not sampled; no frame at the start: not ok
    {
        const Bytes d = prefix(frames_of(3), 107 + 50);
        const MemorySource src(sp(d));
        const AdtsEstimate e = estimate_adts_samples(src, 0, d.size(), kFixed);
        REQUIRE(e.ok);
        CHECK(e.frames == 1);
        CHECK(e.samples == (d.size() * 1024ull) / 107);
        const Bytes n = junk(500);
        const MemorySource nsrc(sp(n));
        CHECK_FALSE(estimate_adts_samples(nsrc, 0, n.size(), kFixed).ok);
        CHECK_FALSE(estimate_adts_samples(src, 5, d.size(), kFixed).ok);
        CHECK_FALSE(estimate_adts_samples(src, 0, 0, kFixed).ok);
        CHECK_FALSE(estimate_adts_samples(src, 0, 106, kFixed).ok);
    }
    // another stream's frame at the start is not sampled
    {
        const Bytes d = frames_of(5);
        const MemorySource src(sp(d));
        CHECK_FALSE(estimate_adts_samples(src, 0, d.size(), AdtsFixedHeader{0, 1, 3, 2}).ok);   // the rate
        CHECK_FALSE(estimate_adts_samples(src, 0, d.size(), AdtsFixedHeader{0, 1, 4, 1}).ok);   // the channel configuration
        CHECK_FALSE(estimate_adts_samples(src, 0, d.size(), AdtsFixedHeader{0, 0, 4, 2}).ok);   // the profile
        CHECK_FALSE(estimate_adts_samples(src, 0, d.size(), AdtsFixedHeader{1, 1, 4, 2}).ok);   // the ID
        CHECK(estimate_adts_samples(src, 0, d.size(), kFixed).ok);
    }
    // a range larger than the 64-bit product would hold: no overflow, the estimate stays exact in the split product
    {
        const Bytes d = frames_of(10);
        const MemorySource src(sp(d));
        const AdtsEstimate e = estimate_adts_samples(src, 0, d.size(), kFixed, 5);
        CHECK(e.samples == 10 * 1024);
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// the first frame
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

AacStart first_of(const Bytes& d, uint64_t begin = 0, uint64_t max_scan = 1 << 20) {
    const MemorySource src(sp(d));
    return find_first_adts_frame(src, begin, d.size(), max_scan);
}

}  // namespace

TEST_CASE("aac first frame: directly at the start one valid frame is enough", "[aac]") {
    const Bytes one = frames_of(1);
    AacStart r = first_of(one);
    CHECK(r.kind == AacStartKind::Adts);
    CHECK(r.offset == 0);
    CHECK(r.skipped == 0);
    REQUIRE(r.header);
    CHECK(r.header->frame_length == 107);
    CHECK(r.header->sample_rate == 44100);
    CHECK(r.scanned == 1);
    // the frame may run past the region: the header is valid
    r = first_of(prefix(frames_of(1), 20));
    CHECK(r.kind == AacStartKind::Adts);
    CHECK(r.offset == 0);
    r = first_of(prefix(frames_of(1), 7));
    CHECK(r.kind == AacStartKind::Adts);
    // fewer than 7 bytes: none
    for (size_t n = 0; n < 7; ++n) CHECK(first_of(prefix(frames_of(1), n)).kind == AacStartKind::None);
    // from a begin that is not 0
    const Bytes d = cat({junk(50), frames_of(1)});
    r = first_of(d, 50);
    CHECK(r.kind == AacStartKind::Adts);
    CHECK(r.offset == 50);
    CHECK(r.skipped == 0);
    // an invalid header at the start is not a frame: the bytes are searched
    Bytes bad = frames_of(5);
    bad[2] = static_cast<std::byte>(0x3C);   // sampling frequency index 15
    r = first_of(bad);
    CHECK(r.kind == AacStartKind::Adts);
    CHECK(r.offset == 107);   // the second frame heads a chain of the remaining four
    CHECK(r.skipped == 107);
}

TEST_CASE("aac first frame: behind zeros or junk the first chain of three frames", "[aac]") {
    {
        const Bytes d = cat({Bytes(300, std::byte{0}), frames_of(8)});
        const AacStart r = first_of(d);
        CHECK(r.kind == AacStartKind::Adts);
        CHECK(r.offset == 300);
        CHECK(r.skipped == 300);
        CHECK(r.scanned == 301);
        REQUIRE(r.header);
        CHECK(r.header->frame_length == 107);
    }
    {
        const Bytes d = cat({junk(120), frames_of(8)});
        const AacStart r = first_of(d);
        CHECK(r.kind == AacStartKind::Adts);
        CHECK(r.offset == 120);
    }
    // a sync-looking header in the junk that heads no chain is passed
    {
        const Bytes d = cat({junk(10), header_len(90), junk(100), frames_of(8)});   // the lone header at 10 would end in the junk (at 100)
        const AacStart r = first_of(d);
        CHECK(r.kind == AacStartKind::Adts);
        CHECK(r.offset == 10 + 7 + 100);
    }
    // two frames and then junk: no chain of three
    {
        const Bytes d = cat({junk(10), frames_of(2), junk(200)});
        CHECK(first_of(d).kind == AacStartKind::None);
    }
    // three frames, the last ending exactly at the end of the region: a chain; one byte missing: none
    {
        const Bytes d = cat({junk(10), frames_of(3)});
        AacStart r = first_of(d);
        CHECK(r.kind == AacStartKind::Adts);
        CHECK(r.offset == 10);
        r = first_of(prefix(d, d.size() - 1));
        CHECK(r.kind == AacStartKind::None);
    }
    // three frames of which the third has another fixed header, or the second
    {
        aacb::Stream other;
        other.frames = 1;
        other.sfi = 3;
        std::vector<aacb::FrameInfo> f;
        const Bytes o = aacb::build_stream(other, f);
        CHECK(first_of(cat({junk(10), frames_of(2), o})).kind == AacStartKind::None);
        CHECK(first_of(cat({junk(10), frames_of(1), o, frames_of(1)})).kind == AacStartKind::None);
        // the chain of the stream is found behind a header of another stream
        const AacStart r = first_of(cat({junk(10), o, frames_of(5)}));
        CHECK(r.kind == AacStartKind::Adts);
        CHECK(r.offset == 10 + o.size());
    }
    // nothing at all
    CHECK(first_of(Bytes(1000, std::byte{0})).kind == AacStartKind::None);
    CHECK(first_of(Bytes{}).kind == AacStartKind::None);
    CHECK(first_of(Bytes(1000, std::byte{0xFF})).kind == AacStartKind::None);
    CHECK(first_of(junk(1000)).kind == AacStartKind::None);
}

TEST_CASE("aac first frame: the ADIF magic, directly or behind junk", "[aac]") {
    const Bytes adif = aacb::build_adif_header(aacb::Adif{});
    AacStart r = first_of(adif);
    CHECK(r.kind == AacStartKind::Adif);
    CHECK(r.offset == 0);
    CHECK_FALSE(r.header);
    r = first_of(cat({Bytes(40, std::byte{0}), adif}));
    CHECK(r.kind == AacStartKind::Adif);
    CHECK(r.offset == 40);
    CHECK(r.skipped == 40);
    // the magic is four bytes: three are not enough
    CHECK(first_of(text("ADI")).kind == AacStartKind::None);
    CHECK(first_of(text("ADIF")).kind == AacStartKind::Adif);
    CHECK(first_of(text("xxADIF")).offset == 2);
    CHECK(first_of(text("ADIG")).kind == AacStartKind::None);
    // whichever comes first
    r = first_of(cat({text("ADIF"), frames_of(5)}));
    CHECK(r.kind == AacStartKind::Adif);
    r = first_of(cat({Bytes(5, std::byte{0}), frames_of(5), text("ADIF")}));
    CHECK(r.kind == AacStartKind::Adts);
    CHECK(r.offset == 5);
}

TEST_CASE("aac first frame: the search is bounded by max_scan (positions begin to begin + max_scan)", "[aac]") {
    const Bytes d = cat({Bytes(100, std::byte{0}), frames_of(8)});
    AacStart r = first_of(d, 0, 100);
    CHECK(r.kind == AacStartKind::Adts);
    CHECK(r.offset == 100);
    r = first_of(d, 0, 99);
    CHECK(r.kind == AacStartKind::None);
    CHECK(r.exhausted);
    CHECK(r.scanned == 100);
    r = first_of(d, 0, 101);
    CHECK(r.offset == 100);
    // the same for the magic and for a begin that is not 0
    const Bytes m = cat({Bytes(60, std::byte{0}), text("ADIF"), junk(30)});
    CHECK(first_of(m, 0, 60).kind == AacStartKind::Adif);
    CHECK(first_of(m, 0, 59).kind == AacStartKind::None);
    CHECK(first_of(m, 10, 50).kind == AacStartKind::Adif);
    CHECK(first_of(m, 10, 49).kind == AacStartKind::None);
    // a region that ends before the limit is not "exhausted"
    r = first_of(Bytes(30, std::byte{0}), 0, 1000);
    CHECK(r.kind == AacStartKind::None);
    CHECK_FALSE(r.exhausted);
    r = first_of(Bytes(30, std::byte{0}), 0, 29);   // the limit lands on the last position of the region: all of it was searched
    CHECK_FALSE(r.exhausted);
    CHECK(r.scanned == 30);
    r = first_of(Bytes(30, std::byte{0}), 0, 28);
    CHECK(r.exhausted);
    CHECK(r.scanned == 29);
    // a huge max_scan does not overflow
    r = first_of(d, 0, UINT64_MAX);
    CHECK(r.offset == 100);
    // reads are in blocks and stay inside the region
    const Bytes z(200 * 1024, std::byte{0});
    const Rec rec(z);
    const AacStart none = find_first_adts_frame(rec, 0, z.size(), 1 << 20);
    CHECK(none.kind == AacStartKind::None);
    CHECK(rec.calls <= 6);
    const Bytes sync(100 * 1024, std::byte{0xFF});
    const Rec rec2(sync);
    CHECK(find_first_adts_frame(rec2, 0, sync.size(), 1 << 20).kind == AacStartKind::None);
    CHECK(rec2.bytes <= 2 * sync.size());
    // the region end limits the search: a frame behind it is not seen
    const Rec rec3(d);
    const AacStart cut = find_first_adts_frame(rec3, 0, 100 + 107 + 107, 1 << 20);   // two frames in the region
    CHECK(cut.kind == AacStartKind::None);
    CHECK(rec3.max_end <= 100 + 214);
}

TEST_CASE("aac first frame: the builder's examples", "[aac]") {
    size_t seen = 0;
    aacb::for_each_example([&](const std::string& name, const aacb::Params& p) {
        const aacb::Built b = aacb::build(p);
        const aacb::Expected& e = b.e;
        uint64_t begin = 0;
        for (const aacb::TagInfo& t : e.tags_front) begin = t.offset + t.size;
        INFO(name);
        const MemorySource src(sp(b.bytes));
        const AacStart r = find_first_adts_frame(src, begin, e.audio_end, 1 << 20);
        if (e.container == "adif") {
            CHECK(r.kind == AacStartKind::Adif);
        } else {
            CHECK(r.kind == AacStartKind::Adts);
            REQUIRE(r.header);
            CHECK(r.header->sample_rate == e.sample_rate);
        }
        CHECK(r.offset == e.first_frame);
        CHECK(r.skipped == e.first_frame - begin);
        ++seen;
    });
    CHECK(seen > 80);
}

TEST_CASE("aac first frame: a file cut at every byte never reads past the region", "[aac]") {
    const Bytes full = cat({Bytes(15, std::byte{0}), frames_of(4, 20)});   // 15 zeros and four frames of 27 bytes
    for (size_t n = 0; n <= full.size(); ++n) {
        const Bytes d = prefix(full, n);
        const Rec rec(d);
        const AacStart r = find_first_adts_frame(rec, 0, d.size(), 1 << 20);
        INFO("cut at " << n);
        // the chain needs three whole frames
        if (n >= 15 + 3 * 27) {
            CHECK(r.kind == AacStartKind::Adts);
            CHECK(r.offset == 15);
        } else {
            CHECK(r.kind == AacStartKind::None);
        }
        CHECK(rec.max_end <= n);
    }
}
