// SPDX-License-Identifier: LGPL-2.1-or-later
// The Ogg reader on files of the builder (tests/support/ogg_builder.hpp, written from docs/formats/ogg-sources.md and checked against the independent
// Python reference tools/check/ogg_reference.py, ffprobe and mutagen by tools/check/ogg_builder_selftest.py) and on pages changed by hand.  Every
// expected value comes from the parameters the builder was given, from the builder's report of the pages and ranges it wrote, from the SHA-256 digests the
// Python reference computed for the exported examples (kOracle below), or from the decisions of the plan for M2.6g, never from the reader.  Every model is
// checked for a consistent layout that covers every byte, consistent tags and valid ranges.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/ogg_headers.hpp"
#include "formats/ogg_page.hpp"
#include "formats/ogg_reader.hpp"
#include "formats/probe.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "model/tags.hpp"
#include "support/memory_io.hpp"
#include "support/ogg_builder.hpp"
#include "tags/fields.hpp"
#include "tags/values.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ob = testsupport::oggb;
using ag4::ChannelMode;
using ag4::Codec;
using ag4::Container;
using ag4::FileModel;
using ag4::LayoutNode;
using ag4::Severity;
using ag4::TagType;
using ag4::Understanding;
using Bytes = ob::Bytes;

namespace {

// The SHA-256 of the audio ranges of every example, computed by tools/check/ogg_reference.py (written from the digest alone) on the exported files, with
// its page count and link count.
struct Oracle {
    const char* name;
    const char* sha256;
    uint64_t pages;
    size_t links;
};
constexpr Oracle kOracle[] = {
    {"chain_four_codecs", "0673e0a96a3ceca2fdb6ba92f62c3a9026156664f8d4655257747d3aa43e3359", 12, 4},
    {"chain_opus_vorbis_opus", "fd769f7e038e888e3c859ab96e8597cb7ca093dfa9248817ff9700ca17a8fbc9", 9, 3},
    {"chain_vorbis_opus", "19505d4a70d9c9c71be3e5391d0bf61d7b7cb2b31d38c35ddfa09534464dc451", 6, 2},
    {"chain_vorbis_vorbis", "4a561d3756d414454a80c131f9efc9b13a983b63116ce2f4b6249032e58fc81c", 6, 2},
    {"flac_header_count_unknown", "2ef2a59e4c7948ff0c259d83a29c1b8f32e11fcf76012102f5c2fad1e8da813a", 3, 1},
    {"flac_mono_24_48k", "dd1f0e17d9b4eb18d1e6e38989bdac9e543a19316772dfb5e7c63fd32011364b", 3, 1},
    {"flac_native_picture", "2ef2a59e4c7948ff0c259d83a29c1b8f32e11fcf76012102f5c2fad1e8da813a", 3, 1},
    {"flac_picture_field", "2ef2a59e4c7948ff0c259d83a29c1b8f32e11fcf76012102f5c2fad1e8da813a", 3, 1},
    {"flac_stereo_16", "2ef2a59e4c7948ff0c259d83a29c1b8f32e11fcf76012102f5c2fad1e8da813a", 3, 1},
    {"flac_total_mismatch", "3514ce958c55fbc3dd618c0bd6aa29f28f81fd47edb12d3082112da9abef5945", 3, 1},
    {"group_skeleton_vorbis", "4eea201f008d50ee91750917ff32494662ac3989e44517b026b43aafa2fb5274", 5, 1},
    {"group_then_chain", "3e66e8c230dc57ba6fda23d965fc3369957e694c1c0df1264537cc614ad482ef", 11, 2},
    {"group_unequal_lengths", "960a0881fd7e7ea47cac24a3f983ecfadc722802cc18ae1ef91878d39446d175", 10, 1},
    {"group_vorbis_opus_foreign", "689eaba4c1fcfa13f99e7a37e6c7f2441cee8d7e8f11bf0dced43cfc51f5025c", 8, 1},
    {"opus_family1_51", "ca44e34b5f6003ca831208e0d7675e95a1188000d5ca891f6314f11db3aaab9b", 3, 1},
    {"opus_family255_3ch", "54295098b719484fc0ef31fec1f78d1b4d70e9aa1b5a3dcecc1882bd06f65195", 3, 1},
    {"opus_gain_inrate_noskip", "2c52615b885dde51e3f5d2487cfbd0d0d72393f801cd691431aa1edb2535c0d2", 3, 1},
    {"opus_granule_below_preskip", "1919484de0f155d873a7045967e9c09adfd2b288b33ac06e588e96630605f17f", 3, 1},
    {"opus_mono", "f7293521080e9dd83e3a012327b9751d94d948005e369ecace5a782026be7bd6", 3, 1},
    {"opus_no_eos", "1919484de0f155d873a7045967e9c09adfd2b288b33ac06e588e96630605f17f", 3, 1},
    {"opus_pictures", "1919484de0f155d873a7045967e9c09adfd2b288b33ac06e588e96630605f17f", 21, 1},
    {"opus_stereo", "1919484de0f155d873a7045967e9c09adfd2b288b33ac06e588e96630605f17f", 3, 1},
    {"opus_tags_trailing", "1919484de0f155d873a7045967e9c09adfd2b288b33ac06e588e96630605f17f", 3, 1},
    {"speex_16k", "4728fe3f6ea9ade4e05cedd26fe43ec5397abb512efc4b29f103eaa6f4c42ec2", 3, 1},
    {"speex_32k_stereo", "6ac572211b5c920b8c6004f6afc2c174410e134fb51ae21be470c8da48207b6f", 3, 1},
    {"speex_8k", "abfa719aadca7828b97fa4bedde253c212009aaa14ece23d41c81b2229527b3a", 3, 1},
    {"speex_picture_field", "4728fe3f6ea9ade4e05cedd26fe43ec5397abb512efc4b29f103eaa6f4c42ec2", 3, 1},
    {"tags_ape_flac", "2ef2a59e4c7948ff0c259d83a29c1b8f32e11fcf76012102f5c2fad1e8da813a", 3, 1},
    {"tags_id3v1_opus", "1919484de0f155d873a7045967e9c09adfd2b288b33ac06e588e96630605f17f", 3, 1},
    {"tags_id3v2_id3v1_ape_speex", "4728fe3f6ea9ade4e05cedd26fe43ec5397abb512efc4b29f103eaa6f4c42ec2", 3, 1},
    {"tags_id3v2_vorbis", "b10e2fa4fa440d565957cb40b960e3b64a38730a2a77b1ce3cd560a7aa2bb98b", 3, 1},
    {"vorbis_big_setup", "14c4ca15a84faccdb7bbd8b4115f7ef71076853d132c179950cd473d902c7a09", 3, 1},
    {"vorbis_framing_clear", "b10e2fa4fa440d565957cb40b960e3b64a38730a2a77b1ce3cd560a7aa2bb98b", 3, 1},
    {"vorbis_framing_missing", "b10e2fa4fa440d565957cb40b960e3b64a38730a2a77b1ce3cd560a7aa2bb98b", 3, 1},
    {"vorbis_lacing_cases", "ae71e709e71ad889e5e07316a5927d744e51802ba073e887c72dec5e2b0ab724", 4, 1},
    {"vorbis_lacing_maxseg_1", "ae71e709e71ad889e5e07316a5927d744e51802ba073e887c72dec5e2b0ab724", 303, 1},
    {"vorbis_lacing_maxseg_2", "ae71e709e71ad889e5e07316a5927d744e51802ba073e887c72dec5e2b0ab724", 153, 1},
    {"vorbis_lacing_maxseg_3", "ae71e709e71ad889e5e07316a5927d744e51802ba073e887c72dec5e2b0ab724", 102, 1},
    {"vorbis_lacing_maxseg_7", "ae71e709e71ad889e5e07316a5927d744e51802ba073e887c72dec5e2b0ab724", 45, 1},
    {"vorbis_last_granule_minus1", "b10e2fa4fa440d565957cb40b960e3b64a38730a2a77b1ce3cd560a7aa2bb98b", 3, 1},
    {"vorbis_mono_22k", "64980b574fdad4826398b5a6fe07d5b845152cb900f42913545284ed7276d586", 3, 1},
    {"vorbis_no_audio", "6b283bbc32beb00bed05de6b583c98c23c80faa2f0c6203e89e8f63b949d00b5", 2, 1},
    {"vorbis_no_eos", "b10e2fa4fa440d565957cb40b960e3b64a38730a2a77b1ce3cd560a7aa2bb98b", 3, 1},
    {"vorbis_no_fields", "b10e2fa4fa440d565957cb40b960e3b64a38730a2a77b1ce3cd560a7aa2bb98b", 3, 1},
    {"vorbis_nonzero_start", "b10e2fa4fa440d565957cb40b960e3b64a38730a2a77b1ce3cd560a7aa2bb98b", 3, 1},
    {"vorbis_pictures", "b10e2fa4fa440d565957cb40b960e3b64a38730a2a77b1ce3cd560a7aa2bb98b", 4, 1},
    {"vorbis_stereo_44k", "b10e2fa4fa440d565957cb40b960e3b64a38730a2a77b1ce3cd560a7aa2bb98b", 3, 1},
    {"vorbis_trimmed_last_granule", "b10e2fa4fa440d565957cb40b960e3b64a38730a2a77b1ce3cd560a7aa2bb98b", 3, 1},
};

void check_model(const FileModel& m, uint64_t size) {
    CHECK(ag4::layout_is_consistent(m.layout, size));
    CHECK(ag4::layout_covered_bytes(m.layout) == size);
    CHECK(ag4::tags_consistent(m, size));
    CHECK(ag4::ranges_valid(m.audio_ranges, size));
}

ag4::ReaderOptions ogg_options() {
    ag4::ReaderOptions o;
    o.extension_hint = "ogg";
    return o;
}

FileModel read(const Bytes& b, const ag4::ReaderOptions& o = ogg_options()) {
    const ag4::MemorySource s{std::span<const std::byte>(b)};
    FileModel m = ag4::read_ogg(s, o);
    check_model(m, b.size());
    return m;
}

ag4::OggWalk walk(const Bytes& b, const FileModel& m, const ag4::Limits& l = ag4::Limits{}) {
    const ag4::MemorySource s{std::span<const std::byte>(b)};
    ag4::OggWalk w = ag4::walk_ogg(s, m, l);
    CHECK(ag4::ranges_valid(w.ranges, b.size()));
    CHECK(w.ranges.exact);
    return w;
}

int status_of(const Bytes& b, const ag4::ReaderOptions& o = ogg_options()) {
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

std::string all_diagnostics(const FileModel& m) {
    std::string out;
    for (const ag4::Diagnostic& d : m.diagnostics.entries()) out += (d.severity == Severity::Warning ? "W " : "I ") + d.text + "\n";
    return out;
}

const LayoutNode* child(const LayoutNode& n, std::string_view name) {
    for (const LayoutNode& c : n.children)
        if (c.name == name) return &c;
    return nullptr;
}

size_t count_nodes(const LayoutNode& n, std::string_view name) {
    size_t k = 0;
    for (const LayoutNode& c : n.children) k += c.name == name ? 1 : 0;
    return k;
}

Bytes cat(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

Bytes slice(const Bytes& b, uint64_t from, uint64_t to) {
    return Bytes(b.begin() + static_cast<std::ptrdiff_t>(from), b.begin() + static_cast<std::ptrdiff_t>(to));
}

// The CRC of the page at `at` written again after a change of its header or body (the builder's bit-by-bit CRC).
void recrc(Bytes& b, uint64_t at) {
    const size_t segments = static_cast<size_t>(b[static_cast<size_t>(at) + 26]);
    size_t size = 27 + segments;
    for (size_t i = 0; i < segments; ++i) size += static_cast<uint8_t>(b[static_cast<size_t>(at) + 27 + i]);
    Bytes page = slice(b, at, at + size);
    for (size_t i = 22; i < 26; ++i) page.at(i) = std::byte{0};   // at(): GCC 13-15 -O3 see a page that could be empty
    const uint32_t c = ob::crc(page);
    for (size_t i = 0; i < 4; ++i) b[static_cast<size_t>(at) + 22 + i] = static_cast<std::byte>((c >> (8 * i)) & 0xFF);
}

void put_le(Bytes& b, uint64_t at, uint64_t v, int n) {
    for (int i = 0; i < n; ++i) b[static_cast<size_t>(at) + static_cast<size_t>(i)] = static_cast<std::byte>((v >> (8 * i)) & 0xFF);
}

const ob::BuiltStream* first_audio(const ob::File& f) {
    for (const ob::BuiltStream& s : f.streams)
        if (s.audio) return &s;
    return nullptr;
}

Codec codec_of(ob::Codec c) {
    switch (c) {
        case ob::Codec::Vorbis: return Codec::Vorbis;
        case ob::Codec::Opus: return Codec::Opus;
        case ob::Codec::Flac: return Codec::Flac;
        case ob::Codec::Speex: return Codec::Speex;
        case ob::Codec::Foreign: break;
    }
    return Codec::Unknown;
}

std::vector<ob::Range> as_ranges(const ag4::AudioRanges& r) {
    std::vector<ob::Range> v;
    for (const ag4::ByteRange& x : r.ranges) v.push_back(ob::Range{x.offset, x.end()});
    return v;
}

// ag4_open on the bytes through custom I/O, for the ABI paths (the digest, the pictures, the item values).
struct Opened {
    testsupport::MemoryStream stream;
    ag4_io io{};
    ag4_file* file = nullptr;
    ag4_status status = AG4_OK;
    explicit Opened(const Bytes& data, const char* extension = "ogg") {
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

std::string sha256_hex(const ag4_file* f) {
    std::vector<uint8_t> out(32, 0);
    int32_t scheme = 0;
    REQUIRE(ag4_audio_digest(f, AG4_DIGEST_SHA256, nullptr, out.data(), 32, &scheme, nullptr) == AG4_OK);
    std::string hex;
    char buf[4];
    for (const uint8_t b : out) {
        std::snprintf(buf, sizeof buf, "%02x", b);
        hex += buf;
    }
    return hex;
}

std::vector<uint8_t> read_picture(const ag4_file* f, int64_t id) {
    int32_t needed = 0;
    REQUIRE(ag4_read_picture(f, id, nullptr, nullptr, 0, &needed, nullptr) == AG4_OK);
    std::vector<uint8_t> out(static_cast<size_t>(needed));
    REQUIRE(ag4_read_picture(f, id, nullptr, out.data(), needed, &needed, nullptr) == AG4_OK);
    return out;
}

std::vector<uint8_t> as_u8(const Bytes& b) {
    std::vector<uint8_t> v;
    for (const std::byte x : b) v.push_back(static_cast<uint8_t>(x));
    return v;
}

}  // namespace

// ---- every example of the builder

TEST_CASE("ogg reader: every builder example against the builder's values and the reference's digest", "[ogg-reader]") {
    size_t examples = 0;
    ob::for_each_example([&](const std::string& name, const ob::FileSpec& spec) {
        INFO(name);
        ++examples;
        const ob::File f = ob::build_file(spec);
        const FileModel m = read(f.bytes);
        INFO(all_diagnostics(m));
        const ob::BuiltStream* a = first_audio(f);
        REQUIRE(a);
        // the identity and the properties of the first audio stream (Decision 6)
        CHECK(m.format.container == Container::Ogg);
        CHECK(m.format.codec == codec_of(a->spec.codec));
        CHECK(m.format.confidence == 100);
        CHECK(m.audio.channels == a->channels);
        CHECK(m.audio.sample_rate == a->sample_rate);
        CHECK_FALSE(m.audio.samples_exact);
        CHECK(m.audio.encoder_delay == static_cast<uint32_t>(a->pre_skip));
        // the duration of the analysis (Decisions 2 and 3): the first audio stream's when the file's last page is its own and the file has one link
        const ob::PageAt& last = f.pages.back();
        const bool one_link = spec.links.size() == 1;
        size_t audio_streams = 0;
        for (const ob::BuiltStream& st : f.streams) audio_streams += st.audio && f.link_of[static_cast<size_t>(&st - f.streams.data())] == 0 ? 1 : 0;
        if (one_link && audio_streams == 1 && &f.streams[last.stream] == a && a->duration_samples) {
            CHECK(m.audio.samples == static_cast<uint64_t>(*a->duration_samples));
        } else {
            CHECK(m.audio.samples == 0);
        }
        // the tags of the first audio stream: the vendor and the fields in order, the pictures
        size_t vorbis = 0;
        for (const ag4::TagInstance& t : m.tags) {
            if (t.type != TagType::VorbisComment) continue;
            ++vorbis;
            REQUIRE(t.items.size() == a->fields.size() + 1);
            CHECK(t.items[0].texts == std::vector<std::string>{a->vendor});
            for (size_t i = 0; i < a->fields.size(); ++i) {
                CHECK(t.items[i + 1].key == a->fields[i].first);
                if (t.items[i + 1].kind == ag4::ItemKind::Text) CHECK(t.items[i + 1].texts == std::vector<std::string>{a->fields[i].second});
            }
            CHECK_FALSE(t.damaged);
            CHECK(t.position == ag4::TagPosition::Inside);
        }
        CHECK(vorbis == 1);
        CHECK(m.pictures.size() == a->spec.comment.pictures.size() + a->spec.flac_native_pictures.size());
        // the diagnostics: none for a plain file
        if (f.diagnostics.empty() && a->diagnostics.empty() && f.streams.size() == spec.links.size()) CHECK(count(m, Severity::Warning) == 0);
        // the analysis: from the first page to the end of the last, not exact
        REQUIRE(m.audio_ranges.ranges.size() == 1);
        CHECK(m.audio_ranges.ranges[0].offset == f.pages.front().offset);
        CHECK(m.audio_ranges.ranges[0].end() == last.offset + f.streams[last.stream].paged.info[last.page].size);
        CHECK_FALSE(m.audio_ranges.exact);
        // the walk: the builder's ranges (equal to the reference's: ogg_builder_selftest.py), the pages, the links, the summed duration (Decision 3)
        const ag4::OggWalk w = walk(f.bytes, m);
        CHECK(as_ranges(w.ranges) == f.audio_ranges);
        // D3: the builder's examples have no damage between their pages; bytes behind the last page (the analysis says so, too) are one region
        if (has(m, Severity::Warning, "behind the last valid page are no page")) {
            REQUIRE(w.ranges.diagnostics.entries().size() == 1);
            CHECK(w.ranges.diagnostics.entries()[0].text.find("1 damaged regions") != std::string::npos);
        } else {
            CHECK(w.ranges.diagnostics.entries().empty());
        }
        CHECK(w.pages == f.pages.size());
        CHECK(w.links.size() == f.links);
        if (f.duration_seconds) {
            CHECK(w.duration_known());
            CHECK(std::fabs(static_cast<double>(w.duration_ms()) - *f.duration_seconds * 1000.0) <= static_cast<double>(f.links));
        } else {
            CHECK_FALSE(w.duration_known());
        }
        // the digest through the C ABI equals the reference's
        const Oracle* oracle = nullptr;
        for (const Oracle& o : kOracle)
            if (name == o.name) oracle = &o;
        REQUIRE(oracle);
        CHECK(w.pages == oracle->pages);
        CHECK(w.links.size() == oracle->links);
        Opened opened(f.bytes);
        REQUIRE(opened.file);
        CHECK(sha256_hex(opened.file) == oracle->sha256);
    });
    CHECK(examples == std::size(kOracle));
}

// ---- the diagnostics of the builder's variants (Decisions 2, 5)

TEST_CASE("ogg reader: eos, granule, pre-skip, STREAMINFO and framing variants", "[ogg-reader]") {
    const auto file = [](ob::StreamSpec s) { return ob::build_single(s); };
    ob::StreamSpec s = ob::vorbis_spec();
    s.eos = false;
    FileModel m = read(file(s).bytes);
    CHECK(has(m, Severity::Warning, "is no eos page"));
    CHECK(m.audio.samples == 8 * 1024);   // the granule is taken
    s = ob::vorbis_spec();
    s.last_granule = -1;
    m = read(file(s).bytes);
    CHECK(has(m, Severity::Warning, "has granule -1"));
    CHECK(m.audio.samples == 0);
    s = ob::vorbis_spec();
    s.last_granule = 5000;
    m = read(file(s).bytes);
    CHECK(m.audio.samples == 5000);   // a trimmed last page: the granule
    CHECK(count(m, Severity::Warning) == 0);
    s = ob::opus_spec();
    s.last_granule = 100;
    m = read(file(s).bytes);
    CHECK(has(m, Severity::Warning, "is below the pre-skip of 312"));
    CHECK(m.audio.samples == 0);
    s = ob::opus_spec();
    s.last_granule = 312;   // exactly the pre-skip: 0 samples, no warning
    m = read(file(s).bytes);
    CHECK_FALSE(has(m, Severity::Warning, "pre-skip"));
    CHECK(m.audio.samples == 0);
    s.last_granule = 313;
    CHECK(read(file(s).bytes).audio.samples == 1);
    s = ob::flac_spec();
    s.flac_total_samples = 5000;
    m = read(file(s).bytes);
    CHECK(has(m, Severity::Warning, "STREAMINFO total samples 5000 differ from the last granule 32768"));
    CHECK(m.audio.samples == 8 * 4096);
    s.flac_total_samples = 8 * 4096;
    CHECK_FALSE(has(read(file(s).bytes), Severity::Warning, "STREAMINFO"));
    s.flac_total_samples = 0;   // unknown: nothing to compare
    CHECK_FALSE(has(read(file(s).bytes), Severity::Warning, "STREAMINFO"));
    s = ob::vorbis_spec();
    s.framing = ob::Framing::Clear;
    m = read(file(s).bytes);
    CHECK(has(m, Severity::Warning, "framing bit of the comment header is not set"));
    CHECK(m.tags.size() == 1);
    s.framing = ob::Framing::Missing;
    m = read(file(s).bytes);
    CHECK(has(m, Severity::Warning, "has no framing bit"));
    CHECK(m.tags.size() == 1);
    CHECK_FALSE(m.tags[0].damaged);
    s = ob::vorbis_spec();
    s.audio_packets = 0;
    m = read(file(s).bytes);
    CHECK(m.audio.samples == 0);
    CHECK(count(m, Severity::Warning) == 0);
}

TEST_CASE("ogg reader: OpusTags with trailing data, a Vorbis comment with bytes behind its framing byte", "[ogg-reader]") {
    ob::StreamSpec s = ob::opus_spec();
    s.comment.trailing = ob::detail::bytes_of_text("\x01trailing");
    FileModel m = read(ob::build_single(s).bytes);
    CHECK(has(m, Severity::Info, "9 bytes of data behind the comments of OpusTags"));
    CHECK(count(m, Severity::Warning) == 0);
    s = ob::vorbis_spec();
    s.comment.trailing = ob::detail::bytes_of_text("xyz");
    m = read(ob::build_single(s).bytes);
    CHECK(has(m, Severity::Info, "3 bytes behind the comment in its packet"));
}

// ---- properties (Decision 6)

TEST_CASE("ogg reader: the properties of the four codecs", "[ogg-reader]") {
    SECTION("Vorbis: the mask of the Vorbis order, the bit rate hints, vbr") {
        ob::StreamSpec s = ob::vorbis_spec(0x1001, 6, 48000);
        s.vorbis.bitrate_nominal = 256000;
        FileModel m = read(ob::build_single(s).bytes);
        CHECK(m.audio.speaker_mask == 0x3F);
        CHECK(m.audio.mode == ChannelMode::Multichannel);
        CHECK(m.audio.bitrate_nominal == 256000);
        CHECK(m.audio.vbr);   // only the nominal is set
        CHECK(m.audio.bits_per_sample == 0);
        CHECK(m.format.version == 0);
        s.vorbis.bitrate_min = s.vorbis.bitrate_max = 256000;
        CHECK_FALSE(read(ob::build_single(s).bytes).audio.vbr);   // min = max > 0: constant
        s.vorbis.bitrate_min = s.vorbis.bitrate_max = -1;
        CHECK(read(ob::build_single(s).bytes).audio.vbr);   // libvorbis's VBR mode writes -1 for both
        s.vorbis.bitrate_min = 128000;
        s.vorbis.bitrate_max = 320000;
        CHECK(read(ob::build_single(s).bytes).audio.vbr);
        s.vorbis.bitrate_nominal = 0;
        s.vorbis.bitrate_min = s.vorbis.bitrate_max = 256000;
        m = read(ob::build_single(s).bytes);
        CHECK(m.audio.vbr);   // no nominal rate
        CHECK(m.audio.bitrate_nominal == m.audio.bitrate_average);
        CHECK(read(ob::build_single(ob::vorbis_spec(1, 1)).bytes).audio.speaker_mask == 0x4);
        CHECK(read(ob::build_single(ob::vorbis_spec(1, 1)).bytes).audio.mode == ChannelMode::Mono);
        CHECK(read(ob::build_single(ob::vorbis_spec(1, 9)).bytes).audio.speaker_mask == 0);
    }
    SECTION("Opus: 48000, pre-skip, gain, input rate, version, the masks of families 0, 1, 255") {
        ob::StreamSpec s = ob::opus_spec();
        s.opus.output_gain = -256;
        s.opus.input_rate = 44100;
        s.opus.pre_skip = 3840;
        s.opus.version = 15;
        FileModel m = read(ob::build_single(s).bytes);
        CHECK(m.audio.sample_rate == 48000);
        CHECK(m.audio.input_sample_rate == 44100);
        CHECK(m.audio.output_gain_q8 == -256);
        CHECK(m.audio.encoder_delay == 3840);
        CHECK(m.audio.samples == 8 * 960);   // the granules start at the pre-skip: 8 packets of 960
        CHECK(m.format.version == 15);
        CHECK(m.audio.speaker_mask == 0x3);
        CHECK(m.audio.vbr);
        s = ob::opus_spec(0x2002, 1);
        CHECK(read(ob::build_single(s).bytes).audio.speaker_mask == 0x4);
        s = ob::opus_spec(0x2003, 6);
        s.opus.family = 1;
        s.opus.stream_count = 4;
        s.opus.coupled_count = 2;
        CHECK(read(ob::build_single(s).bytes).audio.speaker_mask == 0x3F);
        s = ob::opus_spec(0x2004, 3);
        for (const uint8_t family : {uint8_t{2}, uint8_t{254}, uint8_t{255}}) {
            s.opus.family = family;
            s.opus.stream_count = 3;
            s.opus.coupled_count = 0;
            m = read(ob::build_single(s).bytes);
            CHECK(m.audio.channels == 3);       // counted
            CHECK(m.audio.speaker_mask == 0);   // no order (Decision 6)
        }
        // RFC 7845 5.1.1 problems are warnings, the stream is read
        s.opus.family = 1;
        s.opus.stream_count = 0;
        m = read(ob::build_single(s).bytes);
        CHECK(has(m, Severity::Warning, "stream count of 0"));
        CHECK(m.format.codec == Codec::Opus);
    }
    SECTION("FLAC: bits, the default mask, the channel mask field, vbr") {
        ob::StreamSpec s = ob::flac_spec(0x3001, 6, 96000, 24);
        FileModel m = read(ob::build_single(s).bytes);
        CHECK(m.audio.bits_per_sample == 24);
        CHECK(m.audio.sample_rate == 96000);
        CHECK(m.audio.speaker_mask == 0x3F);
        CHECK(m.audio.vbr);
        s.comment.fields.push_back({"WAVEFORMATEXTENSIBLE_CHANNEL_MASK", "0x60F"});
        CHECK(read(ob::build_single(s).bytes).audio.speaker_mask == 0x60F);
        s.comment.fields.back().second = "60F";
        m = read(ob::build_single(s).bytes);
        CHECK(m.audio.speaker_mask == 0x3F);
        CHECK(has(m, Severity::Warning, "the channel mask is not"));
    }
    SECTION("Speex: rate, channels, the vbr field, the bitrate field") {
        ob::StreamSpec s = ob::speex_spec(0x4001, 2, 32000);
        s.speex.bitrate = 24600;
        s.speex.vbr = 1;
        FileModel m = read(ob::build_single(s).bytes);
        CHECK(m.audio.sample_rate == 32000);
        CHECK(m.audio.channels == 2);
        CHECK(m.audio.speaker_mask == 0x3);
        CHECK(m.audio.vbr);
        CHECK(m.audio.bitrate_nominal == 24600);
        s.speex.vbr = 0;
        s.speex.bitrate = -1;
        m = read(ob::build_single(s).bytes);
        CHECK_FALSE(m.audio.vbr);
        CHECK(m.audio.bitrate_nominal == m.audio.bitrate_average);
        CHECK(m.format.codec == Codec::Speex);
        s.speex.header_size = 81;
        CHECK(has(read(ob::build_single(s).bytes), Severity::Warning, "header_size 81"));
    }
    SECTION("the average bit rate: the pages from the first to the last over the duration") {
        const ob::File f = ob::build_single(ob::vorbis_spec());
        const FileModel m = read(f.bytes);
        CHECK(m.audio.bitrate_average == static_cast<uint32_t>(uint64_t{f.bytes.size()} * 8 * 44100 / (8 * 1024)));
    }
}

// ---- Decision 1: the scope

TEST_CASE("ogg reader: streams that are not audio, refused streams, files without audio", "[ogg-reader]") {
    SECTION("a foreign stream is named and skipped") {
        ob::FileSpec fs;
        fs.links = {{ob::foreign_spec(0x5001), ob::vorbis_spec(0x5002)}};
        const ob::File f = ob::build_file(fs);
        const FileModel m = read(f.bytes);
        CHECK(has(m, Severity::Info, "the logical stream 00005001 (Skeleton)"));
        CHECK(m.format.codec == Codec::Vorbis);
        CHECK(count(m, Severity::Warning) == 0);
        // its page body is opaque
        const LayoutNode& first_page = m.layout.children.front();
        CHECK(first_page.name == "page");
        REQUIRE(first_page.children.size() == 2);
        CHECK(first_page.children[1].name == "data");
        CHECK(first_page.children[1].state == Understanding::Opaque);
        ob::StreamSpec unknown = ob::foreign_spec(0x5003);
        unknown.foreign_magic = "ZZZZ";
        fs.links = {{unknown, ob::vorbis_spec(0x5002)}};
        CHECK(has(read(ob::build_file(fs).bytes), Severity::Info, "the logical stream 00005003 (an unknown codec)"));
        // Theora by its magic
        unknown.foreign_magic = "\x80theora";
        fs.links = {{unknown, ob::vorbis_spec(0x5002)}};
        CHECK(has(read(ob::build_file(fs).bytes), Severity::Info, "(Theora)"));
    }
    SECTION("a further audio stream of the group is named; its bytes are audio") {
        ob::FileSpec fs;
        fs.links = {{ob::vorbis_spec(0x7001), ob::opus_spec(0x7002)}};
        const ob::File f = ob::build_file(fs);
        const FileModel m = read(f.bytes);
        CHECK(has(m, Severity::Info, "a further audio stream (Opus, serial number 00007002)"));
        CHECK(m.format.codec == Codec::Vorbis);
        CHECK(m.tags.size() == 1);
    }
    SECTION("no audio stream: UnsupportedFormat") {
        ob::FileSpec fs;
        fs.links = {{ob::foreign_spec(0x5001)}};
        CHECK(status_of(ob::build_file(fs).bytes) == AG4_UNSUPPORTED_FORMAT);
        fs.links = {{ob::foreign_spec(0x5001), ob::foreign_spec(0x5002)}, {ob::vorbis_spec(0x5003)}};
        CHECK(status_of(ob::build_file(fs).bytes) == AG4_UNSUPPORTED_FORMAT);   // the first link decides
    }
    SECTION("OpusHead with a major version above 0: UnsupportedFormat (Decision 6)") {
        for (const uint8_t v : {uint8_t{0x10}, uint8_t{0x21}, uint8_t{0xFF}}) {
            ob::StreamSpec s = ob::opus_spec();
            s.opus.version = v;
            CHECK(status_of(ob::build_single(s).bytes) == AG4_UNSUPPORTED_FORMAT);
        }
        for (const uint8_t v : {uint8_t{0}, uint8_t{1}, uint8_t{0x0F}}) {
            ob::StreamSpec s = ob::opus_spec();
            s.opus.version = v;
            CHECK(status_of(ob::build_single(s).bytes) == 0);
        }
        // a refused Opus stream beside a Vorbis stream: the Vorbis stream is read, the Opus one named
        ob::StreamSpec o = ob::opus_spec(0x7002);
        o.opus.version = 0x10;
        ob::FileSpec fs;
        fs.links = {{o, ob::vorbis_spec(0x7001)}};
        const FileModel m = read(ob::build_file(fs).bytes);
        CHECK(m.format.codec == Codec::Vorbis);
        CHECK(has(m, Severity::Warning, "only the major version 0 is read"));
    }
    SECTION("an identification header that is cut, or does not end on the bos page") {
        ob::StreamSpec s = ob::vorbis_spec();
        ob::File f = ob::build_single(s);
        // the first page holds the 30 bytes of the identification: cut its packet to 29 bytes (lacing value and body) by hand
        Bytes b = f.bytes;
        const uint64_t first_size = f.streams[0].paged.info[0].size;
        Bytes page = slice(b, 0, first_size);
        page[27] = std::byte{29};
        page.erase(page.begin() + 28 + 29);
        b = cat(page, slice(b, first_size, b.size()));
        recrc(b, 0);
        CHECK(status_of(b) == AG4_UNSUPPORTED_FORMAT);
        // a bos page whose first packet continues on the next page
        ob::PageSpec p;
        p.flags = ob::kBos;
        p.serial = 9;
        p.lacing = {255};
        p.body = cat(ob::vorbis_identification(ob::VorbisId{}), Bytes(225, std::byte{1}));
        CHECK(status_of(cat(ob::build_page(p), slice(f.bytes, first_size, f.bytes.size()))) == AG4_UNSUPPORTED_FORMAT);
    }
    SECTION("no page at the start") {
        CHECK(status_of(cat(ob::detail::bytes_of_text("RIFF"), Bytes(100, std::byte{0}))) == AG4_UNSUPPORTED_FORMAT);
        const ob::File f = ob::build_single(ob::vorbis_spec());
        CHECK(status_of(slice(f.bytes, 0, 50)) == AG4_TRUNCATED);   // a cut first page and nothing behind it
    }
}

// ---- Decision 3: chains and groups

TEST_CASE("ogg reader: chained and grouped files: the duration of the analysis, the sum of the walk", "[ogg-reader]") {
    SECTION("a chain: unknown at the analysis, the sum of the links in the walk") {
        ob::FileSpec fs;
        fs.links = {{ob::vorbis_spec(0x6001, 2, 44100)}, {ob::vorbis_spec(0x6002, 1, 22050)}};
        const ob::File f = ob::build_file(fs);
        const FileModel m = read(f.bytes);
        // the head ends with the header packets of the first link: the tail shows the second link's last page (Decision 3)
        CHECK(has(m, Severity::Info, "the last page belongs to the logical stream 00006002, not to the audio stream 00006001"));
        CHECK(m.audio.samples == 0);
        CHECK(m.audio.sample_rate == 44100);   // the first link's properties
        CHECK(count(m, Severity::Warning) == 0);
        const ag4::OggWalk w = walk(f.bytes, m);
        REQUIRE(w.links.size() == 2);
        CHECK(w.links[0].samples == 8 * 1024);
        CHECK(w.links[0].rate == 44100);
        CHECK(w.links[1].samples == 8 * 1024);
        CHECK(w.links[1].rate == 22050);
        CHECK(w.duration_ms() == 8 * 1024 * 1000 / 44100 + 8 * 1024 * 1000 / 22050);
        CHECK(w.audio_streams == 2);
    }
    SECTION("a chain the head does not reach: the last page of another serial number") {
        ob::StreamSpec a = ob::vorbis_spec(0x6001);
        a.comment.fields = {{"TITLE", "x"}};
        ob::FileSpec fs;
        fs.links = {{a}, {ob::opus_spec(0x6002)}};
        const ob::File f = ob::build_file(fs);
        const FileModel m = read(f.bytes);
        CHECK(m.audio.samples == 0);
        CHECK((has(m, Severity::Info, "the file is chained") || has(m, Severity::Info, "the last page belongs to the logical stream 00006002")));
    }
    SECTION("a chain of the same serial number (FFmpeg's concatenation): one link to the analysis, two to the walk") {
        const ob::File one = ob::build_single(ob::vorbis_spec(0x6001));
        ob::StreamSpec second = ob::vorbis_spec(0x6001);
        second.audio_packets = 4;
        const ob::File two = ob::build_single(second);
        const Bytes b = cat(one.bytes, two.bytes);
        const FileModel m = read(b);
        // the last page has the first stream's serial number: the analysis takes it for one link and reports the last link's granule (Decision 3 as
        // written; the walk sums the links)
        CHECK(m.audio.samples == 4 * 1024);
        const ag4::OggWalk w = walk(b, m);
        REQUIRE(w.links.size() == 2);
        CHECK(w.links[0].samples + w.links[1].samples == 12 * 1024);
        std::vector<ob::Range> expected = one.audio_ranges;
        for (const ob::Range& r : two.audio_ranges) expected.push_back(ob::Range{r.begin + one.bytes.size(), r.end + one.bytes.size()});
        CHECK(as_ranges(w.ranges) == expected);
    }
    SECTION("a group of two audio streams") {
        ob::StreamSpec a = ob::vorbis_spec(0x7001);
        ob::StreamSpec b = ob::opus_spec(0x7002);
        b.audio_packets = 20;
        a.max_segments = 2;
        ob::FileSpec fs;
        fs.links = {{a, b}};
        const ob::File f = ob::build_file(fs);
        const FileModel m = read(f.bytes);
        // the last page is the first stream's, but the other audio stream lasts longer: unknown to the analysis
        CHECK(has(m, Severity::Info, "the first link has 2 audio streams"));
        CHECK(m.audio.samples == 0);
        const ag4::OggWalk w = walk(f.bytes, m);
        REQUIRE(w.links.size() == 1);
        CHECK(w.links[0].rate == 48000);   // the longer stream
        CHECK(w.links[0].samples == 20 * 960);
    }
}

// ---- Decision 4: damaged pages, sequence numbers, serial numbers

TEST_CASE("ogg reader: damaged pages, junk and resynchronisation", "[ogg-reader]") {
    ob::StreamSpec spec = ob::vorbis_spec();
    spec.max_segments = 2;   // many pages
    spec.audio_packets = 20;
    spec.packet_size = 600;
    const ob::File f = ob::build_single(spec);
    REQUIRE(f.pages.size() > 10);
    const auto size_of = [&](size_t i) { return f.streams[0].paged.info[f.pages[i].page].size; };
    SECTION("a bad CRC on a header page: a warning, a damaged node, the next valid page") {
        Bytes b = f.bytes;
        const uint64_t at = f.pages[1].offset;   // the comment packet's first page
        b[static_cast<size_t>(at) + 30] ^= std::byte{0xFF};
        const FileModel m = read(b);
        CHECK(has(m, Severity::Warning, "the page is not valid (the checksum does not match)"));
        CHECK(count_nodes(m.layout, "damaged") == 1);
        const LayoutNode* d = child(m.layout, "damaged");
        REQUIRE(d);
        CHECK(d->range.offset == at);
        CHECK(d->state == Understanding::Damaged);
        // the walk leaves the page out
        const ag4::OggWalk w = walk(b, m);
        CHECK(w.pages == f.pages.size() - 1);
        for (const ag4::ByteRange& r : w.ranges.ranges) CHECK((r.end() <= at || r.offset >= at + size_of(1)));
    }
    SECTION("a bad CRC on a page the head does not read changes the walk only") {
        Bytes b = f.bytes;
        const size_t i = f.pages.size() - 3;
        b[static_cast<size_t>(f.pages[i].offset) + 28] ^= std::byte{0x01};
        const FileModel m = read(b);
        CHECK(count(m, Severity::Warning) == 0);
        const ag4::OggWalk w = walk(b, m);
        CHECK(w.pages == f.pages.size() - 1);
        CHECK(w.ranges.ranges.size() == f.audio_ranges.size() - 1);
    }
    SECTION("junk between the pages of the head") {
        const uint64_t at = f.pages[2].offset;
        const Bytes b = cat(cat(slice(f.bytes, 0, at), Bytes(17, std::byte{'x'})), slice(f.bytes, at, f.bytes.size()));
        const FileModel m = read(b);
        CHECK(has(m, Severity::Warning, "no page starts here: the 17 bytes up to the next valid page"));
        const ag4::OggWalk w = walk(b, m);
        CHECK(w.pages == f.pages.size());
        CHECK(w.ranges.ranges.size() == f.audio_ranges.size());
    }
    SECTION("junk and a cut page behind the last page") {
        Bytes b = cat(f.bytes, ob::detail::bytes_of_text("junk behind"));
        FileModel m = read(b);
        CHECK(has(m, Severity::Warning, "11 bytes behind the last valid page are no page"));
        CHECK(m.audio.samples == 20 * 1024);
        CHECK(m.audio_ranges.ranges[0].end() == f.bytes.size());
        b = slice(f.bytes, 0, f.bytes.size() - 5);   // the last page is cut: the page before it is the last
        m = read(b);
        CHECK(has(m, Severity::Warning, "behind the last valid page are no page"));
        CHECK(has(m, Severity::Warning, "is no eos page"));
        CHECK(m.audio_ranges.ranges[0].end() == f.pages[f.pages.size() - 2].offset + size_of(f.pages.size() - 2));
        const ag4::OggWalk w = walk(b, m);
        CHECK(w.pages == f.pages.size() - 1);
    }
    SECTION("a first page that is not valid: the next valid page within the limit") {
        Bytes b = f.bytes;
        b[30] ^= std::byte{0xFF};   // the bos page: the stream starts without its identification, there is no audio stream
        CHECK(status_of(b) == AG4_INVALID_STRUCTURE);   // D8 (owner, 2026-10-23); UnsupportedFormat before
        // junk in front of a valid file behind an "OggS" that is no page
        const Bytes j = cat(ob::detail::bytes_of_text("OggS\x01zzzzzz"), f.bytes);
        const FileModel m = read(j);
        CHECK(has(m, Severity::Warning, "the first page is not valid (stream_structure_version is not 0)"));
        CHECK(m.layout.children.front().name == "damaged");
        CHECK(m.audio.samples == 20 * 1024);
        ag4::ReaderOptions o = ogg_options();
        o.limits.max_scan_without_structure = 4;
        CHECK(status_of(j, o) == AG4_INVALID_STRUCTURE);
    }
    SECTION("junk in front of a bos page that ends the head: the damaged node ends where the page begins (fuzz_ogg)") {
        // a bos page, the first page of the comment packet, 4 bytes of junk, then a bos page (the next link): the head stops at that bos page
        const Bytes page0 = slice(f.bytes, 0, f.pages[1].offset);
        const Bytes page1 = slice(f.bytes, f.pages[1].offset, f.pages[2].offset);
        const Bytes b = cat(cat(cat(page0, page1), Bytes(4, std::byte{'x'})), page0);
        const FileModel m = read(b);
        check_model(m, b.size());
        CHECK(count_nodes(m.layout, "damaged") == 1);
    }
    SECTION("no valid page behind the damage up to the end") {
        Bytes b = slice(f.bytes, 0, f.pages[2].offset + 40);   // the third page is cut
        const FileModel m = read(b);
        CHECK(has(m, Severity::Warning, "no valid page follows up to the end"));
        CHECK(has(m, Severity::Warning, "the header packets of the audio stream end early"));
    }
}

TEST_CASE("ogg reader: sequence numbers, pages behind eos, serial numbers in use, pages without bos", "[ogg-reader]") {
    ob::StreamSpec spec = ob::vorbis_spec();
    spec.max_segments = 1;
    const ob::File f = ob::build_single(spec);
    SECTION("a sequence gap in the head") {
        Bytes b = f.bytes;
        put_le(b, f.pages[2].offset + 18, 7, 4);
        recrc(b, f.pages[2].offset);
        const FileModel m = read(b);
        CHECK(has(m, Severity::Warning, "page sequence number 7 follows 1"));
    }
    SECTION("a page behind the eos page") {
        Bytes b = f.bytes;
        put_le(b, f.pages[1].offset + 5, ob::kEos, 1);
        recrc(b, f.pages[1].offset);
        const FileModel m = read(b);
        CHECK(has(m, Severity::Warning, "a page behind the eos page of the stream"));
    }
    SECTION("the comment behind an eos page is read, and is no sound") {   // found by fuzz_write on 2026-12-26: the walk took it for sound
        ob::PageSpec end;
        end.flags = ob::kEos;
        end.serial = spec.serial;
        end.sequence = 1;
        const Bytes page = ob::build_page(end);
        Bytes b = f.bytes;
        b.insert(b.begin() + static_cast<std::ptrdiff_t>(f.pages[1].offset), page.begin(), page.end());
        REQUIRE(read(b).tags.size() == 1);
        const auto audio = [](const Bytes& bytes) {
            const ag4::MemorySource src(bytes);
            uint64_t total = 0;
            for (const ag4::ByteRange& r : ag4::compute_ogg_audio_ranges(src, ag4::read_ogg(src, ag4::ReaderOptions()), ag4::Limits()).ranges) total += r.length;
            return total;
        };
        CHECK(audio(b) == audio(f.bytes));
    }
    SECTION("a continued flag without an open packet, a packet that is not continued") {
        Bytes b = f.bytes;
        // page 1 starts the comment packet (not continued); setting the flag there continues nothing
        put_le(b, f.pages[1].offset + 5, ob::kContinued, 1);
        recrc(b, f.pages[1].offset);
        FileModel m = read(b);
        CHECK(has(m, Severity::Warning, "the page continues a packet, but no packet is open"));
        b = f.bytes;
        put_le(b, f.pages[3].offset + 5, 0, 1);   // page 3 continues the setup packet (255 + 145 bytes): clear the flag
        recrc(b, f.pages[3].offset);
        m = read(b);
        CHECK(has(m, Severity::Warning, "is not continued on this page: it is dropped"));
    }
    SECTION("a granule on a page where no packet ends") {
        Bytes b = f.bytes;
        put_le(b, f.pages[2].offset + 6, 0, 8);   // page 2 holds the first 255 bytes of the setup packet and ends no packet (max_segments 1)
        recrc(b, f.pages[2].offset);
        CHECK(has(read(b), Severity::Warning, "although no packet ends on the page"));
    }
    SECTION("a bos page with a serial number in use, a page without bos") {
        ob::FileSpec fs;
        ob::StreamSpec v = ob::vorbis_spec(0x10);
        fs.links = {{v, ob::foreign_spec(0x10)}};
        FileModel m = read(ob::build_file(fs).bytes);
        CHECK(has(m, Severity::Warning, "a bos page with the serial number 00000010 while that stream is open"));
        const ob::File g = ob::build_single(ob::vorbis_spec(0x20));
        ob::PageSpec p;
        p.serial = 0x99;
        p.lacing = {4};
        p.body = ob::detail::bytes_of_text("abcd");
        const uint64_t second = g.pages[1].offset;
        const Bytes b = cat(cat(slice(g.bytes, 0, second), ob::build_page(p)), slice(g.bytes, second, g.bytes.size()));
        m = read(b);
        CHECK(has(m, Severity::Warning, "a page of the serial number 00000099 without a bos page"));
        CHECK(m.format.codec == Codec::Vorbis);
        const ag4::OggWalk w = walk(b, m);
        CHECK(as_ranges(w.ranges).size() == g.audio_ranges.size());   // the orphan's body is not audio
    }
    SECTION("a bos page behind the first group while it has not ended") {
        // a FLAC stream that announces more header packets than it has and no audio: the head is still waiting when the next link starts
        ob::StreamSpec a = ob::flac_spec(0x30);
        a.flac_header_packets = 9;
        a.audio_packets = 0;
        a.eos = false;
        ob::FileSpec fs;
        fs.links = {{a}, {ob::vorbis_spec(0x31)}};
        FileModel m = read(ob::build_file(fs).bytes);
        CHECK(has(m, Severity::Warning, "a bos page behind the pages of the first group while a stream of it has no eos page"));
        CHECK(has(m, Severity::Warning, "the header packets of the audio stream end early"));
        CHECK(m.audio.samples == 0);
        a.eos = true;
        fs.links = {{a}, {ob::vorbis_spec(0x31)}};
        m = read(ob::build_file(fs).bytes);
        CHECK(has(m, Severity::Info, "the file is chained: a second link starts at"));
        CHECK_FALSE(has(m, Severity::Warning, "a bos page behind"));
    }
}

// ---- Decision 5: the comment packet, the pictures

TEST_CASE("ogg reader: tags over several pages, pictures read through the page headers", "[ogg-reader]") {
    SECTION("Vorbis: two pictures, the large one runs over two pages") {
        ob::StreamSpec s = ob::vorbis_spec();
        const std::vector<ob::Picture> pics = {ob::Picture{}, ob::Picture{3, "image/jpeg", "Back cover with a longer description", 100, 100, 24, 0, 70000, 11}};
        s.comment.pictures = pics;
        const ob::File f = ob::build_single(s);
        const FileModel m = read(f.bytes);
        REQUIRE(m.pictures.size() == 2);
        CHECK((m.pictures[0].transform & ag4::kTransformOggPages) == 0);   // inside one page
        CHECK((m.pictures[1].transform & ag4::kTransformOggPages) != 0);
        CHECK((m.pictures[1].transform & ag4::kTransformBase64) != 0);
        CHECK(m.pictures[1].size == 70000);
        // the values through the model
        const ag4::MemorySource src{std::span<const std::byte>(f.bytes)};
        for (size_t i = 0; i < 2; ++i) {
            ag4::StoredValue v{m.pictures[i].data, m.pictures[i].transform, m.pictures[i].value_offset, m.pictures[i].size};
            CHECK(ag4::read_value(src, v, ag4::Limits{}, UINT64_MAX) == ob::detail::filler(pics[i].seed, pics[i].data_size));
        }
        // and through the C ABI
        Opened o(f.bytes);
        REQUIRE(o.file);
        int64_t ids[4] = {};
        int32_t n = 0;
        REQUIRE(ag4_list_pictures(o.file, ids, 4, &n, nullptr) == AG4_OK);
        REQUIRE(n == 2);
        CHECK(read_picture(o.file, ids[0]) == as_u8(ob::detail::filler(pics[0].seed, pics[0].data_size)));
        CHECK(read_picture(o.file, ids[1]) == as_u8(ob::detail::filler(pics[1].seed, pics[1].data_size)));
        // the comment packet's pieces are named in the layout
        size_t comment_nodes = 0;
        for (const LayoutNode& p : m.layout.children)
            for (const LayoutNode& c : p.children) comment_nodes += c.name == "comment packet" ? 1 : 0;
        CHECK(comment_nodes == 2);
        CHECK(has(m, Severity::Info, "a picture as base64 in the field METADATA_BLOCK_PICTURE"));
        CHECK_FALSE(has(m, Severity::Info, "RFC 9639 keeps pictures"));
    }
    SECTION("Opus: a comment packet over many pages, with pictures; the raw value of an item over a page boundary") {
        ob::StreamSpec s = ob::opus_spec();
        s.comment.pictures = {ob::Picture{}, ob::Picture{3, "image/jpeg", "Back", 10, 10, 24, 0, 9000, 13}};
        s.max_segments = 3;
        const ob::File f = ob::build_single(s);
        const FileModel m = read(f.bytes);
        REQUIRE(m.pictures.size() == 2);
        Opened o(f.bytes, "opus");
        REQUIRE(o.file);
        int64_t ids[4] = {};
        int32_t n = 0;
        REQUIRE(ag4_list_pictures(o.file, ids, 4, &n, nullptr) == AG4_OK);
        CHECK(read_picture(o.file, ids[1]) == as_u8(ob::detail::filler(13, 9000)));
        // the raw bytes of the vendor item (inside the first page)
        const ag4::Item& vendor = m.tags[0].items[0];
        int32_t needed = 0, type = 0;
        std::vector<uint8_t> raw(64);
        REQUIRE(ag4_read_item_value(o.file, static_cast<int64_t>(vendor.id), nullptr, raw.data(), 64, &needed, &type, nullptr) == AG4_OK);
        CHECK(type == AG4_VALUE_RAW);
        REQUIRE(needed == 4 + 13);
        raw.resize(static_cast<size_t>(needed));
        CHECK(std::string(raw.begin() + 4, raw.end()) == "AG4 oggb test");
        // the first field
        const ag4::Item& title = m.tags[0].items[1];
        CHECK(title.key == "TITLE");
        CHECK(title.texts == std::vector<std::string>{"T\xC3\xA9st Title"});
    }
    SECTION("FLAC: the native PICTURE header packets, one tag per run") {
        ob::StreamSpec s = ob::flac_spec();
        s.flac_native_pictures = {ob::Picture{}, ob::Picture{4, "image/png", "Second", 2, 2, 24, 0, 100000, 21}};
        s.flac_padding_blocks = 1;
        const ob::File f = ob::build_single(s);
        const FileModel m = read(f.bytes);
        REQUIRE(m.tags.size() == 2);
        CHECK(m.tags[0].type == TagType::VorbisComment);
        CHECK(m.tags[1].type == TagType::FlacPictures);
        CHECK(m.tags[1].items.size() == 2);
        REQUIRE(m.pictures.size() == 2);
        CHECK(m.pictures[1].type == ag4::PictureType::BackCover);
        CHECK((m.pictures[1].transform & ag4::kTransformOggPages) != 0);
        CHECK((m.pictures[1].transform & ag4::kTransformBase64) == 0);
        Opened o(f.bytes, "oga");
        REQUIRE(o.file);
        int64_t ids[4] = {};
        int32_t n = 0;
        REQUIRE(ag4_list_pictures(o.file, ids, 4, &n, nullptr) == AG4_OK);
        CHECK(read_picture(o.file, ids[0]) == as_u8(ob::detail::filler(7, 64)));
        CHECK(read_picture(o.file, ids[1]) == as_u8(ob::detail::filler(21, 100000)));
        CHECK(count(m, Severity::Warning) == 0);
        // the pictures of a FLAC-in-Ogg Vorbis comment keep the note of RFC 9639
        ob::StreamSpec g = ob::flac_spec();
        g.comment.pictures = {ob::Picture{}};
        CHECK(has(read(ob::build_single(g).bytes), Severity::Info, "RFC 9639 keeps pictures in PICTURE blocks"));
    }
    SECTION("a comment packet that is not one") {
        ob::StreamSpec s = ob::opus_spec();
        const ob::File f = ob::build_single(s);
        Bytes b = f.bytes;
        const uint64_t at = f.pages[1].offset + 28;   // "OpusTags" at the start of the second page's body
        REQUIRE(b[static_cast<size_t>(at)] == std::byte{'O'});
        b[static_cast<size_t>(at)] = std::byte{'X'};
        recrc(b, f.pages[1].offset);
        const FileModel m = read(b);
        CHECK(has(m, Severity::Warning, "the second packet of the Opus stream is not \"OpusTags\""));
        CHECK(m.tags.empty());
        // the walk keeps the packet in the ranges then (the reference's rule: no comment packet)
        const ag4::OggWalk w = walk(b, m);
        uint64_t bytes = 0;
        for (const ag4::ByteRange& r : w.ranges.ranges) bytes += r.length;
        CHECK(bytes == f.audio_bytes + f.streams[0].packets[1].data.size());
    }
    SECTION("the field priority of FLAC: the Vorbis comment before ID3v2 (Decision 6)") {
        ob::FileSpec fs;
        fs.links = {{ob::vorbis_spec()}};
        fs.id3v2_at_start = true;
        fs.id3v1_at_end = true;
        const FileModel m = read(ob::build_file(fs).bytes);
        CHECK(ag4::field_values(m, ag4::Field::Title) == std::vector<std::string>{"T\xC3\xA9st Title"});
        REQUIRE(m.tags.size() == 3);
        CHECK(m.tags[0].position == ag4::TagPosition::Start);
        CHECK(m.tags[1].type == TagType::VorbisComment);
        CHECK(m.tags[2].position == ag4::TagPosition::End);
        CHECK(has(m, Severity::Info, "RFC 3533 has no place for a tag in front of the first page"));
        CHECK(has(m, Severity::Info, "RFC 3533 has no place for a tag behind the last page"));
        CHECK(count(m, Severity::Warning) == 0);
        // without a field in the Vorbis comment the ID3v2 title is taken
        ob::StreamSpec s = ob::vorbis_spec();
        s.comment.fields.clear();
        fs.links = {{s}};
        CHECK(ag4::field_values(read(ob::build_file(fs).bytes), ag4::Field::Title) == std::vector<std::string>{"Prefix title"});
    }
}

// ---- limits

TEST_CASE("ogg reader: limits and budgets refuse what exceeds them", "[ogg-reader]") {
    ob::StreamSpec s = ob::vorbis_spec();
    s.comment.pictures = {ob::Picture{}, ob::Picture{3, "image/jpeg", "Big", 1, 1, 24, 0, 300000, 5}};
    const ob::File f = ob::build_single(s);
    ag4::ReaderOptions o = ogg_options();
    CHECK(status_of(f.bytes, o) == 0);
    o.limits.max_tag_size = 100000;   // the header packets of the stream are larger
    CHECK(status_of(f.bytes, o) == AG4_LIMIT_EXCEEDED);
    o = ogg_options();
    o.limits.max_pictures_per_file = 1;
    CHECK(status_of(f.bytes, o) == AG4_LIMIT_EXCEEDED);
    o = ogg_options();
    o.limits.max_memory_per_handle = 200000;   // the comment packet (about 400 KB) is held before it is read
    CHECK(status_of(f.bytes, o) == AG4_LIMIT_EXCEEDED);
    o = ogg_options();
    o.limits.max_ogg_pages = 2;
    CHECK(status_of(f.bytes, o) == AG4_WORK_BUDGET_EXCEEDED);
    o = ogg_options();
    o.limits.max_tags_per_file = 1;
    ob::FileSpec fs;
    fs.links = {{ob::vorbis_spec()}};
    fs.id3v2_at_start = true;
    CHECK(status_of(ob::build_file(fs).bytes, o) == AG4_LIMIT_EXCEEDED);
    // the walk: pages and memory
    const FileModel m = read(f.bytes);
    ag4::Limits l;
    l.max_ogg_pages = 3;
    const ag4::MemorySource src{std::span<const std::byte>(f.bytes)};
    CHECK_THROWS_AS(ag4::walk_ogg(src, m, l), ag4::Failure);
    l = ag4::Limits{};
    l.max_memory_per_handle = 64;
    CHECK_THROWS_AS(ag4::walk_ogg(src, m, l), ag4::Failure);
    l = ag4::Limits{};
    l.max_ogg_pages = f.pages.size();
    CHECK(ag4::walk_ogg(src, m, l).pages == f.pages.size());
}

// ---- the layout

TEST_CASE("ogg reader: the layout of the head, the pages not read, the last page; the cap on page nodes", "[ogg-reader]") {
    SECTION("a file whose head is a part of it") {
        ob::StreamSpec s = ob::vorbis_spec();
        s.audio_packets = 400;
        s.max_segments = 4;
        const ob::File f = ob::build_single(s);
        const FileModel m = read(f.bytes);
        const LayoutNode& root = m.layout;
        REQUIRE(root.children.size() == 4);   // the id page, the comment and setup page (the setup ends it), the pages not read, the last page
        CHECK(root.children[0].name == "page");
        CHECK(root.children[0].children[0].name == "header");
        CHECK(root.children[1].children[1].name == "comment packet");
        CHECK(root.children[2].name == "pages");
        CHECK(root.children[2].range.offset == f.pages[2].offset);
        CHECK(root.children[3].name == "page");
        CHECK(root.children[3].range.offset == f.pages.back().offset);
        CHECK(m.audio.samples == 400 * 1024);
    }
    SECTION("more than 1024 pages in the head: the rest is one node") {
        ob::StreamSpec s = ob::vorbis_spec();
        s.max_segments = 1;
        s.comment.fields = {{"LYRICS", std::string(300000, 'a')}};
        const ob::File f = ob::build_single(s);
        REQUIRE(f.pages.size() > 1100);
        const FileModel m = read(f.bytes);
        CHECK(count_nodes(m.layout, "page") <= 1024 + 1);
        CHECK(count_nodes(m.layout, "pages") >= 1);
        CHECK(m.tags.size() == 1);
        CHECK(m.tags[0].items[1].texts[0].size() == 300000);
    }
}

// ---- the probe and the dispatch

TEST_CASE("ogg reader: the probe and ag4_open", "[ogg-reader]") {
    const auto probe = [](const Bytes& b, std::string_view hint = {}) {
        const ag4::MemorySource s{std::span<const std::byte>(b)};
        return ag4::probe(s, hint, ag4::Limits{});
    };
    CHECK(probe(ob::build_single(ob::vorbis_spec()).bytes).codec == Codec::Vorbis);
    CHECK(probe(ob::build_single(ob::opus_spec()).bytes).codec == Codec::Opus);
    CHECK(probe(ob::build_single(ob::flac_spec()).bytes).codec == Codec::Flac);
    CHECK(probe(ob::build_single(ob::speex_spec()).bytes).codec == Codec::Speex);
    CHECK(probe(ob::build_single(ob::speex_spec()).bytes).confidence == 100);
    ob::FileSpec fs;
    fs.links = {{ob::foreign_spec(), ob::vorbis_spec()}};
    const Bytes skeleton_first = ob::build_file(fs).bytes;
    const ag4::FormatInfo low = probe(skeleton_first);
    CHECK(low.container == Container::Ogg);
    CHECK(low.codec == Codec::Unknown);
    CHECK(low.confidence == 50);
    for (const char* e : {"ogg", "OGA", ".opus", "spx"}) CHECK(probe(skeleton_first, e).confidence == 75);
    CHECK(probe(skeleton_first, "mp3").confidence == 50);
    // a header that does not parse behind "OggS": a damaged Ogg file with the low confidence (D8; not Ogg before), the reader decides
    const ag4::FormatInfo damaged = probe(cat(ob::detail::bytes_of_text("OggS\x01"), Bytes(100, std::byte{0})));
    CHECK(damaged.container == Container::Ogg);
    CHECK(damaged.codec == Codec::Unknown);
    CHECK(damaged.confidence == 50);
    CHECK(probe(ob::detail::bytes_of_text("OggS"), "opus").confidence == 75);
    CHECK(probe(ob::detail::bytes_of_text("Ogg"), "opus").container != Container::Ogg);
    // ag4_open reads it; the reader sets the codec
    Opened o(skeleton_first);
    REQUIRE(o.file);
    ag4_identity id{};
    id.struct_size = sizeof id;
    REQUIRE(ag4_get_identity(o.file, &id, nullptr) == AG4_OK);
    CHECK(id.container == AG4_CONTAINER_OGG);
    CHECK(id.codec == AG4_CODEC_VORBIS);
    Opened sp(ob::build_single(ob::speex_spec()).bytes, "spx");
    REQUIRE(ag4_get_identity(sp.file, &id, nullptr) == AG4_OK);
    CHECK(id.codec == AG4_CODEC_SPEEX);
    // the audio ranges through the ABI are the walk's
    const ob::File f = ob::build_single(ob::opus_spec());
    Opened op(f.bytes, "opus");
    int32_t n = 0;
    REQUIRE(ag4_get_audio_ranges(op.file, nullptr, nullptr, 0, &n, nullptr) == AG4_OK);
    std::vector<int64_t> pairs(2 * static_cast<size_t>(n));
    REQUIRE(ag4_get_audio_ranges(op.file, nullptr, pairs.data(), n, &n, nullptr) == AG4_OK);
    REQUIRE(static_cast<size_t>(n) == f.audio_ranges.size());
    for (size_t i = 0; i < f.audio_ranges.size(); ++i) {
        CHECK(static_cast<uint64_t>(pairs[2 * i]) == f.audio_ranges[i].begin);
        CHECK(static_cast<uint64_t>(pairs[2 * i + 1]) == f.audio_ranges[i].end - f.audio_ranges[i].begin);
    }
}

// ---- read_ogg_stream_bytes

TEST_CASE("ogg page: read_ogg_stream_bytes takes the page headers and other streams' pages out", "[ogg-reader]") {
    ob::FileSpec fs;
    ob::StreamSpec a = ob::vorbis_spec(0x7001);
    a.max_segments = 1;
    a.comment.fields = {{"LYRICS", std::string(2000, 'a')}};
    ob::StreamSpec b = ob::opus_spec(0x7002);
    b.max_segments = 1;
    fs.links = {{a, b}};
    const ob::File f = ob::build_file(fs);
    const ag4::MemorySource src{std::span<const std::byte>(f.bytes)};
    // the comment packet of stream a: its bytes in the pages of a, the pages of b between them
    const ob::BuiltStream& s = f.streams[0];
    const Bytes& want = s.packets[1].data;
    std::vector<std::pair<uint64_t, uint64_t>> pieces;   // file ranges of the comment packet
    for (const ob::PageAt& p : f.pages) {
        if (p.stream != 0) continue;
        const ob::PageInfo& info = s.paged.info[p.page];
        for (const ob::Piece& pc : info.pieces)
            if (pc.packet == 1) pieces.push_back({p.offset + info.header_size + pc.offset, pc.size});
    }
    REQUIRE(pieces.size() > 3);
    const uint64_t begin = pieces.front().first + 5, end = pieces.back().first + pieces.back().second - 2;
    const std::vector<std::byte> got = ag4::read_ogg_stream_bytes(src, begin, end, 1 << 20);
    CHECK(got == slice(want, 5, want.size() - 2));
    // inside one page: the bytes as they are
    CHECK(ag4::read_ogg_stream_bytes(src, pieces[0].first, pieces[0].first + 10, 1 << 20) == slice(want, 0, 10));
    // in a page header, behind the end of the file, without a page
    CHECK_THROWS_AS(ag4::read_ogg_stream_bytes(src, f.pages[1].offset + 3, f.pages[1].offset + 10, 1 << 20), ag4::Failure);
    CHECK_THROWS_AS(ag4::read_ogg_stream_bytes(src, begin, f.bytes.size() + 1, 1 << 20), ag4::Failure);
    const Bytes junk(1000, std::byte{'x'});
    const ag4::MemorySource j{std::span<const std::byte>(junk)};
    CHECK_THROWS_AS(ag4::read_ogg_stream_bytes(j, 500, 600, 1 << 20), ag4::Failure);
    // the budget
    CHECK_THROWS_AS(ag4::read_ogg_stream_bytes(src, begin, end, 100), ag4::Failure);
}

// ---- the boundaries the mutation proofs asked for

TEST_CASE("ogg reader: boundaries of the header count, the header bytes, the pre-skip and the raw value over pages", "[ogg-reader]") {
    SECTION("FLAC: the last header packet the count announces is read (a PICTURE as the last one)") {
        ob::StreamSpec s = ob::flac_spec();
        s.flac_native_pictures = {ob::Picture{}};
        s.flac_padding_blocks = 0;   // the PICTURE block is the last header packet
        const FileModel m = read(ob::build_single(s).bytes);
        CHECK(m.pictures.size() == 1);
        CHECK(count(m, Severity::Warning) == 0);
    }
    SECTION("the header packets together above max_tag_size, each of them below it") {
        ob::StreamSpec s = ob::vorbis_spec();
        s.setup_size = 30000;
        const ob::File f = ob::build_single(s);
        ag4::ReaderOptions o = ogg_options();
        o.limits.max_tag_size = 20000;   // the comment packet fits, the setup packet and the comment together do not
        CHECK(status_of(f.bytes, o) == AG4_LIMIT_EXCEEDED);
        o.limits.max_tag_size = 31000;
        CHECK(status_of(f.bytes, o) == 0);
    }
    SECTION("Opus: a last granule one below the pre-skip") {
        ob::StreamSpec s = ob::opus_spec();
        s.last_granule = 311;
        const FileModel m = read(ob::build_single(s).bytes);
        CHECK(has(m, Severity::Warning, "the last granule 311 is below the pre-skip of 312"));
    }
    SECTION("the raw value of a text item over a page boundary through the C ABI") {
        ob::StreamSpec s = ob::opus_spec();
        const std::string lyrics(2000, 'l');
        s.comment.fields = {{"LYRICS", lyrics}};
        s.max_segments = 3;   // 765 bytes per page: the field runs over three pages
        const ob::File f = ob::build_single(s);
        const FileModel m = read(f.bytes);
        REQUIRE(m.tags.size() == 1);
        const ag4::Item& item = m.tags[0].items[1];
        REQUIRE(item.key == "LYRICS");
        CHECK(item.raw.length > 4 + 7 + lyrics.size());   // the hull holds page headers
        Opened o(f.bytes, "opus");
        REQUIRE(o.file);
        int32_t needed = 0, type = 0;
        REQUIRE(ag4_read_item_value(o.file, static_cast<int64_t>(item.id), nullptr, nullptr, 0, &needed, &type, nullptr) == AG4_OK);
        std::vector<uint8_t> raw(static_cast<size_t>(needed));
        REQUIRE(ag4_read_item_value(o.file, static_cast<int64_t>(item.id), nullptr, raw.data(), needed, &needed, &type, nullptr) == AG4_OK);
        CHECK(type == AG4_VALUE_RAW);
        REQUIRE(raw.size() == 4 + 7 + lyrics.size());
        CHECK(std::string(raw.begin() + 4, raw.end()) == "LYRICS=" + lyrics);
    }
}

TEST_CASE("ogg reader: the walk finds a VORBIS_COMMENT that is the only header packet the FLAC count announces", "[ogg-reader]") {
    ob::StreamSpec s = ob::flac_spec();
    s.flac_padding_blocks = 0;   // the count is 1: the comment is the last header packet
    const ob::File f = ob::build_single(s);
    const FileModel m = read(f.bytes);
    CHECK(m.tags.size() == 1);
    CHECK(as_ranges(walk(f.bytes, m).ranges) == f.audio_ranges);
}

// ---- the owner's decisions of Task 7 (2026-10-23): D2, D3, D4, D8

namespace {

// The walk's diagnostics as lines "W|I <path>: <text>".
std::string walk_text(const ag4::OggWalk& w) {
    std::string out;
    for (const ag4::Diagnostic& d : w.ranges.diagnostics.entries())
        out += (d.severity == Severity::Warning ? "W " : "I ") + d.structure_path + ": " + d.text + "\n";
    return out;
}

const ag4::Diagnostic* walk_finding(const ag4::OggWalk& w, std::string_view text) {
    for (const ag4::Diagnostic& d : w.ranges.diagnostics.entries())
        if (d.text.find(text) != std::string::npos) return &d;
    return nullptr;
}

std::string abi_diagnostics(const ag4_file* f) {
    int32_t needed = 0;
    REQUIRE(ag4_get_diagnostics(f, nullptr, 0, &needed, nullptr) == AG4_OK);
    std::string s(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_diagnostics(f, s.data(), needed, &needed, nullptr) == AG4_OK);
    if (!s.empty() && s.back() == '\0') s.pop_back();
    return s;
}

}  // namespace

TEST_CASE("ogg reader: D2 a last granule beyond 10^9 seconds is an unknown duration with a warning", "[ogg-reader]") {
    constexpr uint64_t kSeconds = 1'000'000'000;   // the bound the owner chose (about 31.7 years)
    SECTION("Vorbis: the boundary on both sides, 2^62 and 2^63 - 1") {
        const uint64_t bound = kSeconds * 44100;
        ob::StreamSpec s = ob::vorbis_spec();
        s.last_granule = static_cast<int64_t>(bound);
        FileModel m = read(ob::build_single(s).bytes);
        CHECK(m.audio.samples == bound);
        CHECK(ag4::duration_ms(m.audio) == kSeconds * 1000);
        CHECK_FALSE(has(m, Severity::Warning, "not plausible"));
        for (const int64_t g : {static_cast<int64_t>(bound + 1), int64_t{1} << 62, INT64_MAX}) {
            INFO(g);
            s.last_granule = g;
            const ob::File f = ob::build_single(s);
            m = read(f.bytes);
            CHECK(m.audio.samples == 0);
            CHECK(m.audio.bitrate_average == 0);
            CHECK(has(m, Severity::Warning, "gives more than 1000000000 seconds, which is not plausible: the duration is unknown"));
            // the walk: the link's duration unknown, a warning at the last page
            const ag4::OggWalk w = walk(f.bytes, m);
            REQUIRE(w.links.size() == 1);
            CHECK_FALSE(w.links[0].known);
            CHECK_FALSE(w.duration_known());
            const ag4::Diagnostic* d = walk_finding(w, "1 links have a last granule that gives more than the plausible duration (D2)");
            REQUIRE(d);
            CHECK(d->position == f.pages.back().offset);
            CHECK(d->severity == Severity::Warning);
        }
        s.last_granule = static_cast<int64_t>(bound);
        const ob::File f = ob::build_single(s);
        const ag4::OggWalk w = walk(f.bytes, read(f.bytes));
        CHECK(w.duration_known());
        CHECK(w.duration_ms() == kSeconds * 1000);
        CHECK(w.ranges.diagnostics.entries().empty());
    }
    SECTION("Opus: the bound counts the samples behind the pre-skip") {
        const uint64_t bound = kSeconds * 48000;
        ob::StreamSpec s = ob::opus_spec();   // pre-skip 312
        s.last_granule = static_cast<int64_t>(bound + 312);
        FileModel m = read(ob::build_single(s).bytes);
        CHECK(m.audio.samples == bound);
        CHECK_FALSE(has(m, Severity::Warning, "not plausible"));
        CHECK(walk(ob::build_single(s).bytes, m).duration_known());
        s.last_granule = static_cast<int64_t>(bound + 313);
        const ob::File f = ob::build_single(s);
        m = read(f.bytes);
        CHECK(m.audio.samples == 0);
        CHECK(has(m, Severity::Warning, "not plausible"));
        const ag4::OggWalk w = walk(f.bytes, m);
        CHECK_FALSE(w.duration_known());
        CHECK(walk_finding(w, "plausible duration"));
    }
    SECTION("a chain: one link beyond the bound makes the sum unknown") {
        ob::StreamSpec b = ob::vorbis_spec(0x6002);
        b.last_granule = int64_t{1} << 62;
        ob::FileSpec fs;
        fs.links = {{ob::vorbis_spec(0x6001)}, {b}};
        const ob::File f = ob::build_file(fs);
        const ag4::OggWalk w = walk(f.bytes, read(f.bytes));
        REQUIRE(w.links.size() == 2);
        CHECK(w.links[0].known);
        CHECK_FALSE(w.links[1].known);
        CHECK_FALSE(w.duration_known());
    }
}

TEST_CASE("ogg reader: D3 the walk reports the damage between the pages that the analysis does not read", "[ogg-reader]") {
    ob::StreamSpec spec = ob::vorbis_spec();
    spec.max_segments = 2;   // many pages
    spec.audio_packets = 20;
    spec.packet_size = 600;
    const ob::File f = ob::build_single(spec);
    REQUIRE(f.pages.size() > 25);   // the head reads the first five or so
    const size_t n = f.pages.size();
    const auto off = [&](size_t i) { return f.pages[i].offset; };
    const auto flags = [&](const Bytes& b, size_t i) { return static_cast<uint8_t>(b[static_cast<size_t>(off(i)) + 5]); };
    SECTION("a clean file: nothing") {
        const FileModel m = read(f.bytes);
        CHECK(walk(f.bytes, m).ranges.diagnostics.entries().empty());
    }
    SECTION("stale checksums in the middle: one warning with the count, the bytes and the first five offsets") {
        Bytes b = f.bytes;
        std::vector<size_t> hit;
        for (size_t i = n - 17; i < n - 3; i += 2) {   // every other page: seven regions, each one page
            b[static_cast<size_t>(off(i)) + 28] ^= std::byte{0x01};   // a lacing value: the checksum no longer matches
            hit.push_back(i);
        }
        REQUIRE(hit.size() == 7);
        const FileModel m = read(b);
        CHECK(count(m, Severity::Warning) == 0);   // the analysis stays cheap: it does not read these pages
        const ag4::OggWalk w = walk(b, m);
        INFO(walk_text(w));
        REQUIRE(w.ranges.diagnostics.entries().size() == 1);
        const ag4::Diagnostic& d = w.ranges.diagnostics.entries()[0];
        CHECK(d.severity == Severity::Warning);
        CHECK(d.structure_path == "walk");
        CHECK(d.position == off(hit[0]));
        uint64_t bytes = 0;
        for (const size_t i : hit) bytes += off(i + 1) - off(i);
        std::string expected = "the walk over every page: 7 damaged regions (no page, a cut page, or a page whose checksum does not match) were skipped, " +
                               std::to_string(bytes) + " bytes in all; the first at ";
        for (size_t k = 0; k < 5; ++k) expected += (k ? ", " : "") + std::to_string(off(hit[k]));
        CHECK(d.text == expected);
    }
    SECTION("a sequence gap and a repeated page in the middle") {
        Bytes b = f.bytes;
        put_le(b, off(n - 5) + 18, 1000, 4);
        recrc(b, off(n - 5));
        const FileModel m = read(b);
        CHECK(count(m, Severity::Warning) == 0);
        const ag4::OggWalk w = walk(b, m);
        INFO(walk_text(w));
        const ag4::Diagnostic* d = walk_finding(w, "the walk over every page: 2 page sequence gaps (a page of the stream is missing or repeated); the first at " +
                                                       std::to_string(off(n - 5)) + ", " + std::to_string(off(n - 4)));
        CHECK(d);
        CHECK(w.ranges.diagnostics.entries().size() == 1);
    }
    SECTION("a stray continued flag and a packet that is not continued") {
        // a page that starts a new packet (no continued flag, the page before ends one) gets the flag; a page that continues one loses it
        Bytes b = f.bytes;
        size_t stray = 0, cut = 0;
        for (size_t i = n / 2; i < n - 1 && (stray == 0 || cut == 0); ++i) {
            if (stray == 0 && (flags(f.bytes, i) & ob::kContinued) == 0) stray = i;
            else if (cut == 0 && i > stray + 1 && stray != 0 && (flags(f.bytes, i) & ob::kContinued) != 0) cut = i;
        }
        REQUIRE(stray != 0);
        REQUIRE(cut != 0);
        put_le(b, off(stray) + 5, flags(f.bytes, stray) | ob::kContinued, 1);
        recrc(b, off(stray));
        put_le(b, off(cut) + 5, flags(f.bytes, cut) & 0xFEu, 1);
        recrc(b, off(cut));
        const FileModel m = read(b);
        CHECK(count(m, Severity::Warning) == 0);
        const ag4::OggWalk w = walk(b, m);
        INFO(walk_text(w));
        CHECK(walk_finding(w, "1 pages continue a packet while none is open (the first piece is dropped); at " + std::to_string(off(stray))));
        CHECK(walk_finding(w, "1 packets are not continued on the next page of their stream (they are dropped); at " + std::to_string(off(cut))));
        CHECK(w.ranges.diagnostics.entries().size() == 2);
    }
    SECTION("a bos page of another serial number after audio, while the audio stream is open; a page without a bos page") {
        ob::PageSpec p;
        p.flags = ob::kBos;
        p.serial = 0x77;
        p.lacing = {8};
        p.body = ob::detail::bytes_of_text(std::string_view("fishead\0", 8));
        const uint64_t at = off(n - 4);
        Bytes b = cat(cat(slice(f.bytes, 0, at), ob::build_page(p)), slice(f.bytes, at, f.bytes.size()));
        FileModel m = read(b);
        CHECK(count(m, Severity::Warning) == 0);
        ag4::OggWalk w = walk(b, m);
        INFO(walk_text(w));
        CHECK(walk_finding(w, "1 bos pages start a new link while a stream of the link before has no eos page; at " + std::to_string(at)));
        CHECK(w.ranges.diagnostics.entries().size() == 1);
        CHECK(as_ranges(w.ranges).size() == f.audio_ranges.size());
        // the same page without the bos flag: a page of a serial number without a bos page
        p.flags = 0;
        b = cat(cat(slice(f.bytes, 0, at), ob::build_page(p)), slice(f.bytes, at, f.bytes.size()));
        w = walk(b, read(b));
        INFO(walk_text(w));
        CHECK(walk_finding(w, "1 pages belong to a serial number without a bos page (not audio); at " + std::to_string(at)));
        CHECK(w.ranges.diagnostics.entries().size() == 1);
    }
    SECTION("a bos page with the serial number of the open stream; a page behind the eos page") {
        Bytes b = f.bytes;
        put_le(b, off(n - 4) + 5, flags(f.bytes, n - 4) | ob::kBos, 1);
        recrc(b, off(n - 4));
        ag4::OggWalk w = walk(b, read(b));
        INFO(walk_text(w));
        CHECK(walk_finding(w, "1 bos pages have the serial number of a stream that is open; at " + std::to_string(off(n - 4))));
        b = f.bytes;
        put_le(b, off(n - 4) + 5, flags(f.bytes, n - 4) | ob::kEos, 1);
        recrc(b, off(n - 4));
        w = walk(b, read(b));
        INFO(walk_text(w));
        CHECK(walk_finding(w, "3 pages follow the eos page of their stream; the first at " + std::to_string(off(n - 3))));
    }
    SECTION("junk behind the last page and a chain: the junk counts, a regular chain does not") {
        ob::FileSpec fs;
        fs.links = {{ob::vorbis_spec(0x6001)}, {ob::opus_spec(0x6002)}};
        const ob::File c = ob::build_file(fs);
        CHECK(walk(c.bytes, read(c.bytes)).ranges.diagnostics.entries().empty());
        // a serial number used again after its eos page (FFmpeg's concatenation, D1): a second link, no finding
        const ob::File one = ob::build_single(ob::vorbis_spec(0x6001));
        const Bytes twice = cat(one.bytes, one.bytes);
        CHECK(walk(twice, read(twice)).ranges.diagnostics.entries().empty());
        const Bytes j = cat(f.bytes, ob::detail::bytes_of_text("junk behind"));
        const ag4::OggWalk w = walk(j, read(j));
        CHECK(walk_finding(w, "1 damaged regions (no page, a cut page, or a page whose checksum does not match) were skipped, 11 bytes in all; at " +
                                  std::to_string(f.bytes.size())));
    }
    SECTION("through the C ABI: appended to the analysis's diagnostics once the ranges or the digest were computed") {
        Bytes b = f.bytes;
        b[static_cast<size_t>(off(n - 5)) + 28] ^= std::byte{0x01};
        for (const int how : {0, 1}) {
            Opened o(b);
            REQUIRE(o.file);
            CHECK(abi_diagnostics(o.file).empty());   // the analysis has none, the walk has not run
            if (how == 0) {
                int32_t count_ranges = 0;
                REQUIRE(ag4_get_audio_ranges(o.file, nullptr, nullptr, 0, &count_ranges, nullptr) == AG4_OK);
            } else {
                (void)sha256_hex(o.file);
            }
            const std::string text = abi_diagnostics(o.file);
            CHECK(text == "warning\t" + std::to_string(off(n - 5)) + "\twalk\tthe walk over every page: 1 damaged regions (no page, a cut page, or a page whose "
                                                                      "checksum does not match) were skipped, " +
                              std::to_string(off(n - 4) - off(n - 5)) + " bytes in all; at " + std::to_string(off(n - 5)) + "\n");
        }
        // the analysis's lines stay first
        Bytes c = b;
        c[static_cast<size_t>(off(1)) + 30] ^= std::byte{0xFF};   // a header page: the analysis warns, too
        Opened o(c);
        REQUIRE(o.file);
        const std::string before = abi_diagnostics(o.file);
        CHECK_FALSE(before.empty());
        (void)sha256_hex(o.file);
        const std::string after = abi_diagnostics(o.file);
        CHECK(after.substr(0, before.size()) == before);
        CHECK(after.find("\twalk\tthe walk over every page: 2 damaged regions", before.size()) != std::string::npos);
    }
}

TEST_CASE("ogg reader: D4 a comment count far beyond the packet: the fields that are there, a warning", "[ogg-reader]") {
    for (ob::StreamSpec s : {ob::vorbis_spec(), ob::opus_spec(), ob::flac_spec(), ob::speex_spec()}) {
        INFO(ob::codec_name(s.codec));
        s.comment.fields = {{"TITLE", "T"}, {"ARTIST", "A"}};
        s.comment.declared_count = 100000;   // above max_items_per_tag (65536): LimitExceeded before
        const FileModel m = read(ob::build_single(s).bytes);
        REQUIRE(m.tags.size() == 1);
        CHECK(m.tags[0].damaged);
        REQUIRE(m.tags[0].items.size() == 3);
        CHECK(m.tags[0].items[1].key == "TITLE");
        CHECK(m.tags[0].items[2].texts == std::vector<std::string>{"A"});
        CHECK(has(m, Severity::Warning, "the Vorbis comment holds fewer fields than its count says"));
        CHECK(m.audio.sample_rate != 0);
    }
    // a real overrun stays a limit failure
    ob::StreamSpec s = ob::vorbis_spec();
    s.comment.fields = {{"A", "1"}, {"B", "2"}, {"C", "3"}};
    s.comment.declared_count = 0xFFFFFFFFu;
    ag4::ReaderOptions o = ogg_options();
    o.limits.max_items_per_tag = 2;
    CHECK(status_of(ob::build_single(s).bytes, o) == AG4_LIMIT_EXCEEDED);
    o.limits.max_items_per_tag = 3;
    CHECK(status_of(ob::build_single(s).bytes, o) == AG4_OK);
}

TEST_CASE("ogg reader: D8 a damaged first page of a file that begins with OggS", "[ogg-reader]") {
    ob::StreamSpec spec = ob::vorbis_spec();
    spec.max_segments = 2;
    const ob::File f = ob::build_single(spec);
    const uint64_t first_end = f.pages[1].offset;
    const auto open_status = [](const Bytes& b) {
        Opened o(b);
        return o.status;
    };
    SECTION("a wrong checksum: InvalidStructure (UnsupportedFormat before)") {
        Bytes b = f.bytes;
        put_le(b, 22, 0xDEADBEEF, 4);
        CHECK(status_of(b) == AG4_INVALID_STRUCTURE);
        CHECK(open_status(b) == AG4_INVALID_STRUCTURE);
        put_le(b, 22, 0, 4);   // every checksum 0 on the first page: the same
        CHECK(status_of(b) == AG4_INVALID_STRUCTURE);
    }
    SECTION("a first page cut by the end of the file with a valid page inside it that is no audio: Truncated") {
        // the header of the bos page with 255 segments of 255 bytes, then the second page of the file: the first page reaches past the end
        Bytes b = slice(f.bytes, 0, 26);
        b.push_back(std::byte{255});
        b.insert(b.end(), 255, std::byte{255});
        b = cat(b, slice(f.bytes, first_end, f.pages[2].offset));
        CHECK(status_of(b) == AG4_TRUNCATED);
        CHECK(open_status(b) == AG4_TRUNCATED);
    }
    SECTION("a header that does not parse: InvalidStructure through the probe (UnsupportedFormat before)") {
        Bytes b = f.bytes;
        b[4] = std::byte{1};   // stream_structure_version
        CHECK(status_of(b) == AG4_INVALID_STRUCTURE);
        CHECK(open_status(b) == AG4_INVALID_STRUCTURE);
    }
    SECTION("a file that ends inside the first page: Truncated, also inside its header (UnsupportedFormat before for a cut header)") {
        for (const uint64_t cut : {uint64_t{4}, uint64_t{20}, uint64_t{26}, uint64_t{27}, first_end - 1}) {
            INFO(cut);
            const Bytes b = slice(f.bytes, 0, cut);
            CHECK(status_of(b) == AG4_TRUNCATED);
            CHECK(open_status(b) == AG4_TRUNCATED);
        }
    }
    SECTION("unchanged: no audio stream is UnsupportedFormat, junk in front is not read") {
        ob::FileSpec fs;
        fs.links = {{ob::foreign_spec()}};
        const Bytes foreign = ob::build_file(fs).bytes;
        CHECK(status_of(foreign) == AG4_UNSUPPORTED_FORMAT);
        CHECK(open_status(foreign) == AG4_UNSUPPORTED_FORMAT);
        const Bytes junk = cat(ob::detail::bytes_of_text("junk in front"), f.bytes);   // D7
        CHECK(status_of(junk) == AG4_UNSUPPORTED_FORMAT);
        CHECK(open_status(junk) == AG4_UNSUPPORTED_FORMAT);
    }
    SECTION("a damaged first page with a valid audio bos page behind it is read with a warning (Decision 4, unchanged)") {
        const Bytes b = cat(slice(f.bytes, 0, 20), f.bytes);   // a cut page in front of the file
        const FileModel m = read(b);
        CHECK(has(m, Severity::Warning, "the first page is not valid"));
        CHECK(m.format.codec == Codec::Vorbis);
    }
}
