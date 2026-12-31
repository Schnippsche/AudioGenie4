// SPDX-License-Identifier: LGPL-2.1-or-later
// Writes the seeds of the fuzz targets into <directory>/<target>/: small synthetic files from the builders of the tests (never parts of real
// files), and the reference images of tests/data/images.  Usage: ag4_make_seeds <directory> <tests/data/images>
#include "support/aac_builder.hpp"
#include "support/ape_builder.hpp"
#include "support/asf_builder.hpp"
#include "support/flac_builder.hpp"
#include "support/id3v2_builder.hpp"
#include "support/mp4_builder.hpp"
#include "support/mp4_vectors.hpp"
#include "support/asf_vectors.hpp"
#include "support/ogg_vectors.hpp"
#include "support/mpeg_builder.hpp"
#include "support/ogg_builder.hpp"
#include "support/riff_builder.hpp"
#include "support/musepack_vectors.hpp"
#include "support/tta_vectors.hpp"
#include "support/wavpack_builder.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <tuple>
#include <vector>

namespace fs = std::filesystem;
namespace mb = testsupport::mpegb;
namespace ib = id3v2_builder;
namespace rb = testsupport::riffb;
namespace fb = testsupport::flacb;
namespace m4 = testsupport::mp4b;
namespace ab = testsupport::asfb;
namespace apb = testsupport::apeb;
using Bytes = std::vector<std::byte>;

namespace {

fs::path g_root;
int g_written = 0;

void seed(const std::string& target, const std::string& name, const Bytes& data) {
    const Bytes cut(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(std::min<size_t>(data.size(), 64 * 1024)));
    fs::create_directories(g_root / target);
    std::ofstream out(g_root / target / name, std::ios::binary);
    out.write(reinterpret_cast<const char*>(cut.data()), static_cast<std::streamsize>(cut.size()));
    ++g_written;
    if (target == "fuzz_write" && name.size() > 2 && name.ends_with("_0") && cut.size() > 8) {   // the same file on the route of the rules
        Bytes ruled = cut;
        ruled[2] = (ruled[2] & std::byte{0x3F}) | std::byte{0x80};
        ruled[3] &= std::byte{0x3F};
        ruled[5] |= std::byte{0x0C};
        for (const size_t i : {size_t{1}, size_t{4}}) ruled[i] = static_cast<std::byte>(name.size() * (i + 7) + cut.size());   // the lists
        seed(target, name + "_rules", ruled);
    }
}

void le32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}

// An APE tag (APEv2 specification): items "key\0value", a footer, and a header if `header`; version 1000 or 2000.
Bytes ape(const std::vector<std::pair<std::string, std::string>>& items, bool header, uint32_t version, uint32_t item_flags = 0) {
    Bytes body;
    for (const auto& [key, value] : items) {
        le32(body, static_cast<uint32_t>(value.size()));
        le32(body, item_flags);
        mb::append(body, mb::text(key));
        body.push_back(std::byte{0});
        mb::append(body, mb::text(value));
    }
    auto block = [&](bool is_header) {
        Bytes b = mb::text("APETAGEX");
        le32(b, version);
        le32(b, static_cast<uint32_t>(body.size() + 32));
        le32(b, static_cast<uint32_t>(items.size()));
        le32(b, (header ? 0x80000000u : 0u) | (is_header ? 0x20000000u : 0u));
        mb::append(b, mb::zeros(8));
        return b;
    };
    Bytes out;
    if (header) mb::append(out, block(true));
    mb::append(out, body);
    mb::append(out, block(false));
    return out;
}

Bytes lyrics3v2(const std::string& fields) {
    Bytes b = mb::text("LYRICSBEGIN" + fields);
    char size[7];
    std::snprintf(size, sizeof size, "%06zu", 11 + fields.size());
    mb::append(b, mb::text(std::string(size) + "LYRICS200"));
    return b;
}


// ---- MP4 (M2.6c): files of the builder tests/support/mp4_builder.hpp

void put32(Bytes& b, size_t at, uint32_t v) {
    for (int k = 0; k < 4 && at + static_cast<size_t>(k) < b.size(); ++k) b[at + static_cast<size_t>(k)] = static_cast<std::byte>((v >> (24 - 8 * k)) & 0xFF);
}

// the offset of the first occurrence of a box type (the 4 bytes of the type)
size_t find_type(const Bytes& b, const char* type) {
    for (size_t i = 4; i + 4 <= b.size(); ++i)
        if (std::memcmp(b.data() + i, type, 4) == 0) return i;
    return 4;
}

Bytes sub(const Bytes& b, size_t from) { return Bytes(b.begin() + static_cast<std::ptrdiff_t>(std::min(from, b.size())), b.end()); }
Bytes prefixed(std::initializer_list<int> head, const Bytes& rest) { return m4::cat({m4::bytes_of(head), rest}); }

m4::MovieSpec movie(std::vector<m4::TrackSpec> tracks) {
    m4::MovieSpec s;
    s.tracks = std::move(tracks);
    return s;
}
m4::MovieSpec qt_movie(std::vector<m4::TrackSpec> tracks) {
    m4::MovieSpec s = movie(std::move(tracks));
    s.ftyp = m4::FtypSpec{"qt  ", 0x20050300, {"qt  "}};
    return s;
}

void mp4_file(const std::string& name, const Bytes& bytes) {
    seed("fuzz_mp4", name, bytes);
    seed("fuzz_open", "mp4_" + name, bytes);
}
void mp4_movie(const std::string& name, const m4::MovieSpec& spec) {
    try {
        mp4_file(name, m4::file_of(spec).bytes);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "mp4 seed %s: %s\n", name.c_str(), e.what());
        std::exit(1);
    }
}

const Bytes kPng = m4::bytes_of({0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 0, 1, 0, 0, 0, 1, 8, 2, 0, 0, 0, 0x90, 0x77, 0x53, 0xDE});
const Bytes kJpeg = m4::bytes_of({0xFF, 0xD8, 0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0, 0xFF, 0xD9});

// the metadata parts shared by the seeds of fuzz_mp4 and fuzz_mp4_meta
struct MetaParts {
    m4::Part ilst, mdta, qt, asset, chpl, id32;
};
MetaParts meta_parts() {
    MetaParts p;
    p.ilst = m4::itunes_meta({m4::text_item_multi(m4::cc("nam"), {"Title", "Second"}),
                              m4::text_item(m4::cc("ART"), "Artist"),
                              m4::text_item("aART", "Album artist"),
                              m4::text_item_utf16(m4::cc("wrt"), u"Tiä", "Ti\xC3\xA4"),
                              m4::gnre(18),
                              m4::trkn(3, 12),
                              m4::disk(1, 2),
                              m4::int_item("tmpo", 120, 2),
                              m4::int_item("rtng", 1, 1),
                              m4::int_item("cpil", 1, 1),
                              m4::float32_item("xxxf", 1.5f, "1.5"),
                              m4::freeform_text("com.apple.iTunes", "iTunSMPB", " 00000000 00000840 000001CA 0000000000010000 00000000 00000000 00000000"),
                              m4::binary_item("xxxb", 0, m4::bytes_of({1, 2, 3})),
                              m4::covr({m4::Image{13, kJpeg}, m4::Image{14, kPng}, m4::Image{0, m4::bytes_of({1, 2, 3, 4})}})},
                             24);
    const std::vector<m4::MdtaKey> keys = {{"mdta", "com.apple.quicktime.artist"}, {"mdta", "com.apple.quicktime.creationdate"}, {"mdta", "com.apple.quicktime.artwork"}};
    p.mdta = m4::mdta_meta(keys, {m4::mdta_text(1, keys[0].value, "M-artist"), m4::mdta_text(2, keys[1].value, "2011-02-03T04:05:06Z"),
                                  m4::mdta_artwork(3, m4::Image{14, kPng})});
    p.qt = m4::udta({m4::qt_text_item(m4::cc("nam"), {m4::qt_string_iso("eng", "English"), m4::qt_string_iso("deu", "Deutsch")}),
                     m4::qt_text_item(m4::cc("ART"), {m4::qt_string_utf16("eng", u"Aä", "A\xC3\xA4")}),
                     m4::qt_text_item(m4::cc("cmt"), {m4::qt_string_mac(5, m4::bytes_of({'G', 0x9F, 'x'}), "G\xC3\xA4x")})});
    p.asset = m4::udta({m4::asset_text("perf", "eng", "3-performer"), m4::asset_albm("eng", "3-album", 7u), m4::asset_yrrc(2004), m4::asset_urat(3),
                        m4::asset_kywd("eng", {"a", "b"}), m4::asset_loci("eng", "Place", 0, 1 << 16, 2 << 16, 3 << 16, "body", "notes"), m4::asset_thmb(kJpeg),
                        m4::asset_rtng("ABCD", "EFGH", "eng", "info"), m4::asset_clsf("ABCD", 1, "eng", "info"),
                        m4::asset_text("titl", "deu", "T\xC3\xA4", true, u"Tä")});
    p.chpl = m4::udta({m4::chpl(1, {{0, "Intro"}, {61000, "Second"}, {125500, "Gr\xC3\xBC\xC3\x9F" "e"}})});
    p.id32 = m4::id32_meta({m4::id32_box("eng", m4::id3v2_text_tag({{"TIT2", "File level"}, {"TPE1", "Art"}}), {}),
                            m4::id32_box("deu", m4::id3v2_text_tag({{"TALB", "Zweiter"}}), {})});
    return p;
}

void mp4_seeds() {
    // the codecs
    m4::tracks::Aac lc;
    lc.frames = 12;
    mp4_movie("aac_lc", movie({m4::tracks::aac(lc)}));
    m4::tracks::Aac four = lc;
    four.esds_four_byte_lengths = true;
    mp4_movie("aac_four_byte_lengths", movie({m4::tracks::aac(four)}));
    m4::tracks::Aac he = lc;
    he.config.rate = 22050;
    he.config.sbr = true;
    he.config.ext_rate = 44100;
    he.config.signalling = m4::AscSignalling::Hierarchical;
    he.frame_duration = 2048;
    mp4_movie("aac_he", movie({m4::tracks::aac(he)}));
    m4::tracks::Aac ps = he;
    ps.config.ps = true;
    ps.config.channel_config = 1;
    ps.channels = 1;
    mp4_movie("aac_he_v2", movie({m4::tracks::aac(ps)}));
    m4::tracks::Aac back = he;
    back.config.signalling = m4::AscSignalling::Backward;
    mp4_movie("aac_backward_sbr", movie({m4::tracks::aac(back)}));
    m4::tracks::Aac qtw = lc;
    qtw.quicktime_wave = true;
    mp4_movie("aac_quicktime_wave", qt_movie({m4::tracks::aac(qtw)}));
    m4::tracks::Aac pce = lc;
    pce.config.channel_config = 0;
    m4::Pce pe;
    pe.front = {{true, 0}, {false, 1}};
    pe.lfe = {0};
    pe.comment = "pce";
    pce.config.pce = pe;
    mp4_movie("aac_pce", movie({m4::tracks::aac(pce)}));
    m4::tracks::Alac al;
    al.frames_total = 5000;
    mp4_movie("alac", movie({m4::tracks::alac(al)}));
    m4::tracks::Alac alq = al;
    alq.quicktime_form = true;
    alq.layout_tag = 0x650002;
    mp4_movie("alac_quicktime", qt_movie({m4::tracks::alac(alq)}));
    m4::tracks::Flac fl;
    fl.total = 6000;
    mp4_movie("flac", movie({m4::tracks::flac(fl)}));
    mp4_movie("opus", movie({m4::tracks::opus(m4::Dops{})}));
    m4::Dops surround;
    surround.channels = 6;
    surround.family = 1;
    surround.stream_count = 4;
    surround.coupled_count = 2;
    surround.mapping = {0, 4, 1, 2, 3, 5};
    mp4_movie("opus_family1", movie({m4::tracks::opus(surround)}));
    m4::Dac3 d3;
    mp4_movie("ac3", movie({m4::tracks::ac3(d3)}));
    mp4_movie("eac3", movie({m4::tracks::eac3(640, {m4::Dec3Sub{}}, 48000, 6)}));
    m4::Dec3Sub dep;
    dep.num_dep_sub = 1;
    dep.chan_loc = 0x10;
    mp4_movie("eac3_dependent", movie({m4::tracks::eac3(768, {dep, m4::Dec3Sub{}}, 48000, 8)}));
    mb::FrameSpec cd;
    mp4_movie("mp3_esds", movie({m4::tracks::mp3_esds(cd, 6)}));
    mp4_movie("mp3_esds_69", movie({m4::tracks::mp3_esds(cd, 6, 0x69)}));
    mp4_movie("mp3_quicktime", qt_movie({m4::tracks::mp3_qt(cd, 6)}));
    for (const char* format : {"twos", "sowt", "in24", "fl32", "lpcm", "raw "}) {
        m4::tracks::Pcm p;
        const std::string f = format;
        p.format = f;
        p.frames = 300;
        p.chunk_frames = 100;
        if (f == "in24") p.bits = 24, p.qt_version = 1;
        if (f == "fl32") p.bits = 32, p.qt_version = 1;
        if (f == "sowt") p.qt_version = 1;
        if (f == "lpcm") p.qt_version = 2, p.little_endian = true;
        if (f == "raw ") p.bits = 8, p.channels = 1;
        mp4_movie("pcm_" + f.substr(0, 3), qt_movie({m4::tracks::pcm(p)}));
    }
    m4::tracks::Pcm iso;
    iso.iso = true;
    iso.frames = 300;
    iso.chunk_frames = 100;
    mp4_movie("pcm_iso_twos", movie({m4::tracks::pcm(iso)}));

    // the tags of every kind and the chapters
    const MetaParts mp = meta_parts();
    {
        m4::MovieSpec s = movie({m4::tracks::aac(lc)});
        s.moov_extra = m4::udta({mp.ilst});
        mp4_movie("tags_ilst", s);
        s.moov_extra = mp.mdta;
        mp4_movie("tags_mdta", s);
        s.moov_extra = mp.qt;
        mp4_movie("tags_udta_quicktime", s);
        s.moov_extra = mp.asset;
        mp4_movie("tags_udta_3gpp", s);
        s.moov_extra = m4::join({m4::udta({mp.ilst}), mp.mdta, mp.qt, mp.asset, mp.chpl});
        s.file_extra = mp.id32;
        s.tracks[0].extra = m4::udta({m4::qt_text_item(m4::cc("nam"), {m4::qt_string_iso("eng", "Track title")})});
        mp4_movie("tags_all_kinds", s);
        s = movie({m4::tracks::aac(lc)});
        s.moov_extra = m4::udta({m4::itunes_meta({m4::text_item(m4::cc("nam"), "No version and flags")}, 0, false)});
        mp4_movie("tags_ilst_quicktime_meta", s);
    }
    {
        m4::TrackSpec audio = m4::tracks::aac(lc);
        audio.tref = {{"chap", {2}}};
        m4::MovieSpec s = movie({audio, m4::chapter_track(2, {{0, "Intro"}, {150, "Middle"}, {300, "End"}}, 464)});
        s.moov_extra = mp.chpl;
        mp4_movie("chapters_track_and_chpl", s);
        mp4_movie("chapters_quicktime_text", qt_movie({audio, m4::chapter_track(2, {{0, "A"}, {100, "B"}}, 464, false)}));
        mp4_movie("chapters_utf16", movie({audio, m4::chapter_track(2, {{0, "A"}, {100, "B"}}, 464, true, true, {u"Aä", u"B"})}));
    }

    // the layouts and the fragments
    {
        m4::MovieSpec s = movie({m4::tracks::aac(lc)});
        s.mdat_first = true;
        mp4_movie("layout_mdat_first", s);
        s = movie({m4::tracks::aac(lc)});
        s.mdat_count = 2;
        s.free_between = true;
        mp4_movie("layout_two_mdat_free", s);
        s = movie({m4::tracks::aac(lc)});
        s.mdat_large = true;
        mp4_movie("layout_large_mdat", s);
        s = movie({m4::tracks::aac(lc)});
        s.last_mdat_size0 = true;
        mp4_movie("layout_last_mdat_size0", s);
        s = movie({m4::tracks::aac(lc)});
        s.header_version = 1;
        s.tracks[0].header_version = 1;
        s.tracks[0].use_co64 = true;
        mp4_movie("layout_version1_co64", s);
        s = movie({m4::tracks::aac(lc)});
        s.tracks[0].size_mode = m4::SizeMode::Constant;
        mp4_movie("layout_stsz_constant", s);
        for (const m4::SizeMode mode : {m4::SizeMode::Stz2_4, m4::SizeMode::Stz2_8, m4::SizeMode::Stz2_16}) {
            m4::MovieSpec z = movie({m4::tracks::aac(lc)});
            z.tracks[0].size_mode = mode;
            mp4_movie("layout_stz2_" + std::to_string(static_cast<int>(mode)), z);
        }
        s = movie({m4::tracks::aac(lc)});
        s.tracks[0].roll = true;
        mp4_movie("layout_roll", s);
        m4::TrackSpec second = m4::tracks::alac(al);
        second.track_id = 2;
        s = movie({m4::tracks::aac(lc), second});
        s.interleave = true;
        mp4_movie("layout_two_audio_tracks", s);
        s = movie({m4::tracks::aac(lc)});
        s.tracks[0].data_self = false;
        mp4_movie("layout_external_data", s);
        s = movie({m4::tracks::aac(lc)});
        s.trailer = m4::bytes_of({1, 2, 3});
        mp4_movie("layout_trailer", s);
    }
    m4::tracks::Aac twenty;   // 20 access units: the two fragments of 10
    for (const m4::BaseMode mode : {m4::BaseMode::DefaultBaseIsMoof, m4::BaseMode::Explicit, m4::BaseMode::Implicit}) {
        m4::MovieSpec s = movie({m4::tracks::aac(twenty)});
        s.fragment_options.mehd_version = mode == m4::BaseMode::DefaultBaseIsMoof ? 1 : -1;
        for (int f = 0; f < 2; ++f) {
            m4::FragmentSpec fs;
            fs.sequence = static_cast<uint32_t>(f + 1);
            m4::TrafSpec t;
            t.base = mode;
            m4::RunSpec r1, r2;
            r1.count = 6;
            r2.count = 4;
            t.runs = {r1, r2};
            fs.trafs = {t};
            s.fragments.push_back(fs);
        }
        if (mode == m4::BaseMode::DefaultBaseIsMoof) {
            s.fragment_options.sidx = true;
            s.fragment_options.mfra_tfra_version = 1;
        }
        mp4_movie("fragments_base" + std::to_string(static_cast<int>(mode)), s);
        if (mode == m4::BaseMode::Explicit) {
            s.fragment_options.mvex = false;
            mp4_movie("fragments_without_mvex", s);
        }
    }

    // damaged files: cut, patched sizes and counts
    const Bytes base = m4::file_of(movie({m4::tracks::aac(lc)})).bytes;
    m4::MovieSpec tagged_spec = movie({m4::tracks::aac(lc)});
    tagged_spec.moov_extra = m4::join({m4::udta({mp.ilst}), mp.chpl});
    const Bytes tagged = m4::file_of(tagged_spec).bytes;
    for (const size_t cut : {4u, 12u, 30u, 100u, 250u, 400u}) {
        if (cut < base.size()) mp4_file("damaged_cut_" + std::to_string(cut), Bytes(base.begin(), base.begin() + static_cast<std::ptrdiff_t>(cut)));
        if (cut < tagged.size()) mp4_file("damaged_tagged_cut_" + std::to_string(cut), Bytes(tagged.begin(), tagged.begin() + static_cast<std::ptrdiff_t>(cut)));
    }
    {
        Bytes b = base;
        put32(b, find_type(b, "moov") - 4, 0x7FFFFFF0);
        mp4_file("damaged_moov_size_huge", b);
        b = base;
        put32(b, find_type(b, "moov") - 4, 3);
        mp4_file("damaged_moov_size_small", b);
        b = base;
        put32(b, find_type(b, "stsz") + 8, 0xFFFFFFF0);
        mp4_file("damaged_stsz_count_huge", b);
        b = base;
        put32(b, find_type(b, "stts") + 4, 0xFFFFFF00);
        mp4_file("damaged_stts_count_huge", b);
        b = base;
        put32(b, find_type(b, "stco") + 4, 0xFFFFFF00);
        mp4_file("damaged_stco_count_huge", b);
        b = base;
        put32(b, find_type(b, "stsc") + 4, 0xFFFFFF00);
        mp4_file("damaged_stsc_count_huge", b);
        b = base;
        put32(b, find_type(b, "mdhd") + 12, 0);
        mp4_file("damaged_timescale_zero", b);
        b = base;
        put32(b, find_type(b, "stco") + 8, 0xFFFFFFF0);
        mp4_file("damaged_chunk_offset_huge", b);
        b = base;
        put32(b, find_type(b, "esds") + 9, 0xFFFFFFFF);
        mp4_file("damaged_esds_lengths", b);
        b = tagged;
        put32(b, find_type(b, "ilst") - 4, 0x00FFFFF0);
        mp4_file("damaged_ilst_size", b);
        b = tagged;
        put32(b, find_type(b, "chpl") + 4, 0x01000000);
        mp4_file("damaged_chpl_count", b);
        b = base;
        put32(b, 0, 1);   // a 64-bit size that is cut off
        mp4_file("damaged_ftyp_large_size_truncated", Bytes(b.begin(), b.begin() + 12));
        mp4_file("damaged_no_moov", Bytes(base.begin(), base.begin() + static_cast<std::ptrdiff_t>(find_type(base, "moov") - 4)));
        mp4_file("damaged_box_chain_zeros", m4::cat({m4::box("ftyp", m4::cat({m4::text("M4A "), m4::u32(0), m4::text("M4A ")})), m4::zeros(64)}));
    }
    // a movie with many boxes of one kind: the walk's budget and the memory
    {
        Bytes many;
        for (int i = 0; i < 2000; ++i) m4::append(many, m4::box("free", {}));
        mp4_file("many_empty_boxes", m4::cat({m4::box("ftyp", m4::cat({m4::text("M4A "), m4::u32(0), m4::text("M4A ")})), m4::box("moov", many)}));
    }

    // fuzz_mp4_meta: [wrap, duration (4 bytes)] and the boxes (see fuzz_mp4_meta)
    const Bytes dur = m4::bytes_of({0x40, 0x0D, 0x03, 0});   // 200000 ms
    const auto meta = [&](const std::string& name, int wrap, const Bytes& body) { seed("fuzz_mp4_meta", name, m4::cat({m4::bytes_of({wrap}), dur, body})); };
    meta("ilst", 0, m4::box("moov", m4::udta({mp.ilst}).bytes));
    meta("ilst_inner", 3, m4::udta({mp.ilst}).bytes);
    meta("mdta", 0, m4::box("moov", mp.mdta.bytes));
    meta("mdta_inner", 1, mp.mdta.bytes);
    meta("udta_quicktime", 0, m4::box("moov", mp.qt.bytes));
    meta("udta_quicktime_inner", 1, sub(mp.qt.bytes, 8));
    meta("udta_3gpp", 0, m4::box("moov", mp.asset.bytes));
    meta("udta_3gpp_inner", 1, sub(mp.asset.bytes, 8));
    meta("chpl", 0, m4::box("moov", mp.chpl.bytes));
    meta("chpl_inner", 1, sub(mp.chpl.bytes, 8));
    meta("id32", 0, mp.id32.bytes);
    meta("id32_inner", 4, sub(mp.id32.bytes, 12));
    {   // the chapter text track: timescale, media duration, count, {offset, size, duration} (u16 each), the file the samples point into
        const Bytes s0 = m4::text_sample("Intro"), s1 = m4::text_sample("Second"), s2 = m4::text_sample_utf16(u"Grüße");
        Bytes head = m4::bytes_of({0xE8, 0x03, 0, 0, 0x20, 0xA1, 0x07, 0, 3});
        const auto triple = [&](size_t off, size_t size, unsigned d) {
            return m4::bytes_of({static_cast<int>(off & 0xFF), static_cast<int>(off >> 8), static_cast<int>(size & 0xFF), static_cast<int>(size >> 8),
                                 static_cast<int>(d & 0xFF), static_cast<int>(d >> 8)});
        };
        m4::append(head, triple(0, s0.size(), 1000));
        m4::append(head, triple(s0.size(), s1.size(), 2000));
        m4::append(head, triple(s0.size() + s1.size(), s2.size(), 3000));
        seed("fuzz_mp4_meta", "chapter_track", m4::cat({m4::bytes_of({0x80}), head, s0, s1, s2}));
    }

    // fuzz_mp4_codec: [selector] and the payload of the box (see fuzz_mp4_codec)
    const auto codec = [&](const std::string& name, int sel, const Bytes& payload) { seed("fuzz_mp4_codec", name, prefixed({sel}, payload)); };
    m4::Asc plain;
    codec("asc_lc", 1, m4::asc(plain));
    m4::Asc ha;
    ha.rate = 22050;
    ha.sbr = true;
    ha.ext_rate = 44100;
    ha.signalling = m4::AscSignalling::Hierarchical;
    codec("asc_he", 1, m4::asc(ha));
    ha.ps = true;
    ha.channel_config = 1;
    codec("asc_ps", 1, m4::asc(ha));
    ha.ps = false;
    ha.signalling = m4::AscSignalling::Backward;
    codec("asc_backward", 1, m4::asc(ha));
    m4::Asc ld = plain;
    ld.aot = 23;
    ld.frame_length_flag = true;
    ld.ep_config = 1;
    codec("asc_ld_ep", 1, m4::asc(ld));
    m4::Asc scalable = plain;
    scalable.aot = 6;
    scalable.layer_nr = 2;
    scalable.depends_on_core = true;
    scalable.core_coder_delay = 100;
    scalable.extension_flag = true;
    codec("asc_scalable", 1, m4::asc(scalable));
    m4::Asc explicit_rate = plain;
    explicit_rate.rate = 12345;
    codec("asc_explicit_rate", 1, m4::asc(explicit_rate));
    m4::Asc with_pce = plain;
    with_pce.channel_config = 0;
    m4::Pce pc;
    pc.front = {{true, 0}, {false, 1}};
    pc.side = {{true, 2}};
    pc.back = {{false, 3}};
    pc.lfe = {0};
    pc.assoc = {1};
    pc.coupling = {{true, 2}};
    pc.mono_mixdown = 1;
    pc.stereo_mixdown = 2;
    pc.matrix_mixdown = std::make_pair(1u, true);
    pc.comment = "comment";
    with_pce.pce = pc;
    codec("asc_pce", 1, m4::asc(with_pce));
    m4::EsdsSpec es;
    es.es_id = 1;
    es.max_bitrate = 16000;
    es.avg_bitrate = 12000;
    es.decoder_specific_info = m4::asc(plain);
    codec("esds_aac", 0, sub(m4::esds(es), 12));
    es.length_bytes = 4;
    es.depends_on_es_id = 2;
    es.ocr_es_id = 3;
    es.url = "http://x";
    es.priority = 5;
    codec("esds_all_flags", 0, sub(m4::esds(es), 12));
    m4::EsdsSpec mpeg_es;
    mpeg_es.oti = 0x6B;
    codec("esds_mpeg_audio", 0, sub(m4::esds(mpeg_es), 12));
    codec("dac3", 2, sub(m4::dac3(d3), 8));
    m4::Dac3 reserved = d3;
    reserved.fscod = 3;
    reserved.bit_rate_code = 31;
    codec("dac3_reserved", 2, sub(m4::dac3(reserved), 8));
    m4::Dec3Sub many;
    many.num_dep_sub = 2;
    many.chan_loc = 0x1FF;
    codec("dec3", 3, sub(m4::dec3(640, {m4::Dec3Sub{}}), 8));
    codec("dec3_dependent", 3, sub(m4::dec3(768, {many, m4::Dec3Sub{}}), 8));
    codec("dops", 4, sub(m4::dops(m4::Dops{}), 8));
    codec("dops_family1", 4, sub(m4::dops(surround), 8));
    testsupport::flacb::StreamInfo si;
    si.rate = 44100;
    si.channels = 2;
    si.bits = 16;
    si.total_samples = 12000;
    const Bytes dfla = sub(m4::dfla({testsupport::flacb::streaminfo_block(si)}), 12);
    codec("dfla", 5, dfla);
    const m4::AlacCookie ck;
    codec("alac", 6, sub(m4::alac_box(ck), 12));
    codec("alac_with_layout", 6, sub(m4::alac_box(ck, 0x650002u), 12));
    seed("fuzz_mp4_codec", "alac_chan_box", prefixed({0x86}, sub(m4::alac_box(ck), 12)));
    for (const int oti : {0x6B, 0x69, 0x6D}) codec("mpeg_sample_" + std::to_string(oti), 7, prefixed({oti}, mb::cbr(2, cd)));
    // read_codec_config: format, which ranges, which more, the payload
    const auto entry = [&](const std::string& name, const char* format, int has, int more, const Bytes& payload) {
        seed("fuzz_mp4_codec", name, m4::cat({m4::bytes_of({8}), m4::text(format), m4::bytes_of({has, more}), payload}));
    };
    entry("entry_mp4a", "mp4a", 1, 0, sub(m4::esds(es), 12));
    entry("entry_mp3_esds", ".mp3", 1, 8, m4::cat({sub(m4::esds(mpeg_es), 12), mb::cbr(2, cd)}));
    entry("entry_ac3", "ac-3", 2, 0, sub(m4::dac3(d3), 8));
    entry("entry_ec3", "ec-3", 4, 0, sub(m4::dec3(640, {m4::Dec3Sub{}}), 8));
    entry("entry_opus", "Opus", 8, 0, sub(m4::dops(m4::Dops{}), 8));
    entry("entry_flac", "fLaC", 16, 0, dfla);
    entry("entry_alac_chan", "alac", 32, 1, sub(m4::alac_box(ck), 12));
    entry("entry_enca", "enca", 128 | 1, 0, sub(m4::esds(es), 12));
    entry("entry_wave_qt", "mp4a", 64 | 1, 2, sub(m4::esds(es), 12));
    entry("entry_lpcm_v2", "lpcm", 0, 4, m4::zeros(16));
    entry("entry_twos_v1", "twos", 0, 2, m4::zeros(16));
}

// ---- ASF (M2.6d): files of tests/support/asf_builder.hpp, the payloads of its objects, and damaged files
Bytes asf_payload_of(const Bytes& object) { return Bytes(object.begin() + 24, object.end()); }

uint64_t asf_le(const Bytes& b, size_t at, int n) {
    uint64_t v = 0;
    for (int i = n - 1; i >= 0; --i) v = (v << 8) | static_cast<uint8_t>(b[at + static_cast<size_t>(i)]);
    return v;
}

// The children of the Header Object of a built file, as {offset, size}.
std::vector<std::pair<size_t, size_t>> asf_children(const Bytes& file) {
    std::vector<std::pair<size_t, size_t>> r;
    const size_t end = static_cast<size_t>(asf_le(file, 16, 8));
    for (size_t p = 30; p + 24 <= end;) {
        const size_t size = static_cast<size_t>(asf_le(file, p + 16, 8));
        r.emplace_back(p, size);
        p += size;
    }
    return r;
}

Bytes prefixed_byte(int selector, const Bytes& payload) {
    Bytes r{static_cast<std::byte>(selector)};
    r.insert(r.end(), payload.begin(), payload.end());
    return r;
}

void asf_seeds() {
    const Bytes png = {std::byte{0x89}, std::byte{'P'}, std::byte{'N'}, std::byte{'G'}, std::byte{0x0D}, std::byte{0x0A}, std::byte{0x1A}, std::byte{0x0A}};
    std::vector<std::pair<std::string, ab::FileSpec>> specs;
    {
        ab::FileSpec p;
        specs.push_back({"plain", p});
        ab::FileSpec tags;
        tags.title = "Title \xC3\xA4\xE2\x82\xAC";
        tags.author = "Artist";
        tags.copyright = "(c)";
        tags.description = "Comment";
        tags.rating = "5";
        tags.extended = {ab::string_attr("WM/AlbumTitle", "Album"), ab::string_attr("WM/Year", "2020"), ab::string_attr("WM/TrackNumber", "3/12"),
                         ab::bool_attr("WM/IsCompilation", true), ab::dword_attr("D", 7), ab::qword_attr("Q", 1ull << 40), ab::word_attr("W", 9),
                         ab::bytes_attr("Y", {std::byte{1}, std::byte{2}}), ab::bytes_attr("WM/Picture", ab::picture_value(3, "image/png", "front", png))};
        tags.languages = {"en-US", "de-DE"};
        tags.metadata = {ab::dword_attr("IsVBR", 1), ab::string_attr("S", "meta")};
        tags.metadata[0].stream = 1;
        ab::Attr lib = ab::string_attr("L", "lib");
        lib.language = 1;
        tags.library = {lib, ab::guid_attr("G", ab::id::kHeader), ab::bytes_attr("WM/Picture", ab::picture_value(4, "image/jpeg", "", png))};
        specs.push_back({"all_tags", tags});
        ab::FileSpec multiple;
        multiple.multiple_payloads = true;
        multiple.error_correction = true;
        multiple.packet_size = 600;
        specs.push_back({"multiple_payloads", multiple});
        ab::FileSpec unnamed;
        unnamed.has_content = false;
        unnamed.header_padding = 200;
        unnamed.extension_children = {ab::padding_object(60)};
        unnamed.header_children = {ab::codec_list("WMA", "128 kbps", {}), ab::stream_bitrates({{1, 128000}}),
                                   ab::object("2211B3FB-BD23-11D2-B4B7-00A0C955FC6E", Bytes(20, std::byte{3})),
                                   ab::object("00112233-4455-6677-8899-AABBCCDDEEFF", Bytes(8, std::byte{1}))};
        unnamed.top_level_after_data = {ab::object("00112233-4455-6677-8899-AABBCCDDEEFF", Bytes(8, std::byte{1}))};
        specs.push_back({"other_objects", unnamed});
        ab::FileSpec broadcast;
        broadcast.broadcast = true;
        specs.push_back({"broadcast_flag", broadcast});
        ab::FileSpec pro;
        pro.audio.format_tag = 0x0162;
        pro.audio.channels = 6;
        pro.audio.spread = false;
        pro.audio.wma_tail = false;
        pro.audio.extra = Bytes(18, std::byte{1});
        specs.push_back({"wma_pro", pro});
    }
    for (const auto& [name, spec] : specs) {
        const ab::Built b = ab::build(spec);
        seed("fuzz_asf", name, b.bytes);
        seed("fuzz_open", "asf_" + name, b.bytes);
    }
    {
        ab::FileSpec bs;
        bs.broadcast = true;
        bs.simple_index = false;
        const Bytes unfinished = ab::unfinished_recording(ab::build(bs));
        seed("fuzz_asf", "unfinished_recording", unfinished);
        seed("fuzz_open", "asf_unfinished_recording", unfinished);
    }
    // damaged files
    {
        ab::FileSpec spec;
        spec.extended = {ab::string_attr("A", "1")};
        spec.metadata = {ab::dword_attr("M", 1)};
        spec.languages = {"en"};
        const ab::Built b = ab::build(spec);
        const auto cut = [&](const std::string& name, size_t at) {
            const Bytes c(b.bytes.begin(), b.bytes.begin() + static_cast<std::ptrdiff_t>(std::min(at, b.bytes.size())));
            seed("fuzz_asf", name, c);
            seed("fuzz_open", "asf_" + name, c);
        };
        cut("cut_in_header_guid", 10);
        cut("cut_after_header_fixed", 30);
        cut("cut_in_file_properties", 80);
        cut("cut_in_extension", static_cast<size_t>(b.header_size) - 20);
        cut("cut_header_end", static_cast<size_t>(b.header_size));
        cut("cut_in_data_header", static_cast<size_t>(b.data_offset) + 30);
        cut("cut_in_packets", static_cast<size_t>(b.data_offset) + 300);
        cut("cut_before_index", static_cast<size_t>(b.data_offset + b.data_size) + 10);
        const auto patch = [&](const std::string& name, size_t at, uint64_t value, int n) {
            Bytes c = b.bytes;
            for (int i = 0; i < n; ++i) c[at + static_cast<size_t>(i)] = static_cast<std::byte>((value >> (8 * i)) & 0xFF);
            seed("fuzz_asf", name, c);
            seed("fuzz_open", "asf_" + name, c);
        };
        patch("header_size_huge", 16, ~0ull, 8);
        patch("header_size_29", 16, 29, 8);
        patch("header_count_huge", 24, 0xFFFFFFFFull, 4);
        patch("child_size_huge", 30 + 16, ~0ull, 8);
        patch("child_size_small", 30 + 16, 10, 8);
        patch("data_size_huge", static_cast<size_t>(b.data_offset) + 16, ~0ull, 8);
        patch("data_size_zero", static_cast<size_t>(b.data_offset) + 16, 0, 8);
        patch("data_size_30", static_cast<size_t>(b.data_offset) + 16, 30, 8);
        patch("packet_count_huge", static_cast<size_t>(b.data_offset) + 40, ~0ull, 8);
        patch("preroll_huge", 30 + 24 + 56, ~0ull, 8);
        patch("play_duration_huge", 30 + 24 + 40, ~0ull, 8);
        patch("flags_all", 30 + 24 + 64, 0xFFFFFFFFull, 4);
        const auto kids = asf_children(b.bytes);
        patch("stream_type_specific_huge", kids[1].first + 24 + 40, 0xFFFFFFFFull, 4);
        patch("stream_number_zero", kids[1].first + 24 + 48, 0, 2);
        patch("extension_data_size_huge", kids[2].first + 24 + 18, 0xFFFFFFFFull, 4);
        patch("extension_child_size_huge", kids[2].first + 46 + 16, ~0ull, 8);
        const Bytes tiny(b.bytes.begin(), b.bytes.begin() + 30);
        seed("fuzz_asf", "header_only", tiny);
        seed("fuzz_asf", "twenty_zero_objects", mb::cat({tiny, Bytes(24 * 20, std::byte{0})}));
    }
    // the attribute objects (byte 0: 0 Content Description, 1 Extended, 2 Metadata, 3 Metadata Library)
    {
        const Bytes content = ab::content_description("Title", "Artist", "", "Comment", "5");
        const Bytes extended = ab::extended_content({ab::string_attr("S", "x"), ab::bool_attr("B", true), ab::dword_attr("D", 1), ab::qword_attr("Q", 2),
                                                     ab::word_attr("W", 3), ab::bytes_attr("Y", {std::byte{1}}), ab::guid_attr("G", ab::id::kHeader),
                                                     ab::bytes_attr("WM/Picture", ab::picture_value(3, "image/png", "front", png))});
        ab::Attr bound = ab::dword_attr("IsVBR", 1);
        bound.stream = 1;
        const Bytes metadata = ab::metadata({bound, ab::bool_attr("B", true), ab::bytes_attr("WM/Picture", ab::picture_value(4, "image/png", "", png))});
        ab::Attr lang = ab::string_attr("L", "x");
        lang.language = 1;
        const Bytes library = ab::metadata_library({lang, ab::guid_attr("G", ab::id::kData), ab::bool_attr("B", false),
                                                    ab::bytes_attr("WM/Picture", ab::picture_value(3, "image/png", "d", png))});
        seed("fuzz_asf_attributes", "content", prefixed_byte(0, asf_payload_of(content)));
        seed("fuzz_asf_attributes", "extended", prefixed_byte(1, asf_payload_of(extended)));
        seed("fuzz_asf_attributes", "metadata", prefixed_byte(2, asf_payload_of(metadata)));
        seed("fuzz_asf_attributes", "library", prefixed_byte(3, asf_payload_of(library)));
        seed("fuzz_asf_attributes", "extended_as_library", prefixed_byte(3, asf_payload_of(extended)));
        seed("fuzz_asf_attributes", "library_as_extended", prefixed_byte(1, asf_payload_of(library)));
        ab::Bytes cut = asf_payload_of(extended);
        cut.resize(cut.size() - 7);
        seed("fuzz_asf_attributes", "extended_cut", prefixed_byte(1, cut));
        seed("fuzz_asf_attributes", "empty_extended", prefixed_byte(1, Bytes{std::byte{0}, std::byte{0}}));
        seed("fuzz_asf_attributes", "count_huge", prefixed_byte(2, Bytes{std::byte{0xFF}, std::byte{0xFF}}));
        seed("fuzz_asf_attributes", "bad_picture", prefixed_byte(1, asf_payload_of(ab::extended_content({ab::bytes_attr("WM/Picture", Bytes(12, std::byte{0xFF}))}))));
        seed("fuzz_asf_attributes", "odd_utf16", prefixed_byte(0, mb::cat({Bytes{std::byte{3}, std::byte{0}}, Bytes(8, std::byte{0}), Bytes{std::byte{0x41}, std::byte{0}, std::byte{0x41}}})));
    }
    // the parsers of the header objects (byte 0 chooses: 0 File Properties, 1 Stream Properties, 2 Extended Stream Properties, 3 Header Extension,
    // 4 Data header, 5 Language List, 6 Header Object, 7 the object walk)
    {
        ab::FileSpec spec;
        spec.languages = {"en-US", "de-DE"};
        spec.metadata = {ab::dword_attr("M", 1)};
        const ab::Built b = ab::build(spec);
        const auto kids = asf_children(b.bytes);
        const auto payload = [&](size_t index) {
            return Bytes(b.bytes.begin() + static_cast<std::ptrdiff_t>(kids[index].first + 24), b.bytes.begin() + static_cast<std::ptrdiff_t>(kids[index].first + kids[index].second));
        };
        seed("fuzz_asf_object", "file_properties", prefixed_byte(0, payload(0)));
        seed("fuzz_asf_object", "stream_properties", prefixed_byte(1, payload(1)));
        const Bytes extension = payload(2);
        seed("fuzz_asf_object", "header_extension", prefixed_byte(3, extension));
        seed("fuzz_asf_object", "language_list", prefixed_byte(5, asf_payload_of(ab::language_list({"en-US", "fr"}))));
        seed("fuzz_asf_object", "data_header", prefixed_byte(4, Bytes(b.bytes.begin() + static_cast<std::ptrdiff_t>(b.data_offset + 24), b.bytes.begin() + static_cast<std::ptrdiff_t>(b.data_offset + 50))));
        seed("fuzz_asf_object", "header_fixed", prefixed_byte(6, Bytes(b.bytes.begin(), b.bytes.begin() + 30)));
        seed("fuzz_asf_object", "walk_header", prefixed_byte(7, Bytes(b.bytes.begin() + 30, b.bytes.begin() + static_cast<std::ptrdiff_t>(b.header_size))));
        // an Extended Stream Properties Object payload with a name, an extension system and the embedded Stream Properties Object
        Bytes e;
        const auto put = [&](uint64_t v, int n) {
            for (int i = 0; i < n; ++i) e.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
        };
        put(0, 8);
        put(60000, 8);
        put(128000, 4);
        for (int i = 0; i < 6; ++i) put(0, 4);
        put(0, 4);
        put(1, 2);
        put(0, 2);
        put(0, 8);
        put(1, 2);
        put(1, 2);
        const Bytes name = ab::wstr("A");
        put(0, 2);
        put(name.size(), 2);
        e.insert(e.end(), name.begin(), name.end());
        const Bytes system = ab::guid("399595EC-8667-4E2D-8FDB-98814CE76C1E");
        e.insert(e.end(), system.begin(), system.end());
        put(0xFFFF, 2);
        put(0, 4);
        const Bytes sp(b.bytes.begin() + static_cast<std::ptrdiff_t>(kids[1].first), b.bytes.begin() + static_cast<std::ptrdiff_t>(kids[1].first + kids[1].second));
        e.insert(e.end(), sp.begin(), sp.end());
        seed("fuzz_asf_object", "extended_stream", prefixed_byte(2, e));
        Bytes huge = e;
        huge[60] = std::byte{0xFF};
        huge[61] = std::byte{0xFF};
        seed("fuzz_asf_object", "extended_stream_counts_huge", prefixed_byte(2, huge));
    }
}

// ---- Monkey's Audio (M2.6e): the example files of tests/support/ape_builder.hpp (all formats and versions), damaged files and minimal inputs
void ape_audio_seeds() {
    apb::for_each_example([](const std::string& name, const apb::Spec& spec) {
        const apb::Built b = apb::build(spec);
        seed("fuzz_ape_audio", name, b.bytes);
        seed("fuzz_open", "ape_audio_" + name, b.bytes);
    });
    const auto magic = [](const char* text) {
        Bytes b;
        for (const char* c = text; *c; ++c) b.push_back(static_cast<std::byte>(*c));
        return b;
    };
    const apb::Built nb = apb::build(apb::Spec{});
    apb::Spec os;
    os.version = 3900;
    os.peak_level = true;
    os.seek_elements = true;
    const apb::Built ob = apb::build(os);
    const auto cut = [&](const std::string& name, const Bytes& whole, size_t at) {
        const Bytes c(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(std::min(at, whole.size())));
        seed("fuzz_ape_audio", name, c);
        seed("fuzz_open", "ape_audio_" + name, c);
    };
    const auto patch = [&](const std::string& name, const Bytes& whole, size_t at, uint64_t value, int n) {
        Bytes c = whole;
        for (int i = 0; i < n; ++i) c[at + static_cast<size_t>(i)] = static_cast<std::byte>((value >> (8 * i)) & 0xFF);
        seed("fuzz_ape_audio", name, c);
        seed("fuzz_open", "ape_audio_" + name, c);
    };
    // minimal inputs
    seed("fuzz_ape_audio", "magic_only", magic("MAC "));
    seed("fuzz_ape_audio", "magic_and_version", mb::cat({magic("MAC "), Bytes{std::byte{0x56}, std::byte{0x0F}}}));
    seed("fuzz_ape_audio", "no_magic", Bytes(200, std::byte{0}));
    seed("fuzz_ape_audio", "junk_then_magic", mb::cat({Bytes(1000, std::byte{0x5A}), nb.bytes}));
    seed("fuzz_ape_audio", "magic_then_zeros", mb::cat({magic("MAC "), Bytes(120, std::byte{0})}));
    // cuts of the new format at every part, of the old format in the header
    cut("new_cut_in_magic", nb.bytes, 3);
    cut("new_cut_in_descriptor", nb.bytes, 30);
    cut("new_cut_in_header", nb.bytes, 60);
    cut("new_cut_in_seek_table", nb.bytes, static_cast<size_t>(nb.seek_table_offset) + 5);
    cut("new_cut_in_frames", nb.bytes, static_cast<size_t>(nb.first_frame_offset) + 300);
    cut("old_cut_in_header", ob.bytes, 20);
    cut("old_cut_in_extras", ob.bytes, static_cast<size_t>(ob.descriptor_offset) + 34);
    cut("old_cut_in_seek_table", ob.bytes, static_cast<size_t>(ob.seek_table_offset) + 3);
    // sizes and counts patched (new format: descriptor at 0, APE_HEADER at 52)
    patch("new_version_3000", nb.bytes, 4, 30, 2);
    patch("new_version_4000", nb.bytes, 4, 40, 2);
    patch("new_descriptor_bytes_huge", nb.bytes, 8, 0xFFFFFFFFull, 4);
    patch("new_descriptor_bytes_small", nb.bytes, 8, 10, 4);
    patch("new_header_bytes_huge", nb.bytes, 12, 0xFFFFFFFFull, 4);
    patch("new_header_bytes_small", nb.bytes, 12, 3, 4);
    patch("new_seek_table_bytes_huge", nb.bytes, 16, 0xFFFFFFFFull, 4);
    patch("new_header_data_bytes_huge", nb.bytes, 20, 0xFFFFFFFFull, 4);
    patch("new_frame_data_bytes_huge", nb.bytes, 24, 0xFFFFFFFFull, 4);
    patch("new_frame_data_high_huge", nb.bytes, 28, 0xFFFFFFFFull, 4);
    patch("new_terminating_bytes_huge", nb.bytes, 32, 0xFFFFFFFFull, 4);
    patch("new_blocks_per_frame_zero", nb.bytes, 56, 0, 4);
    patch("new_final_frame_blocks_huge", nb.bytes, 60, 0xFFFFFFFFull, 4);
    patch("new_total_frames_huge", nb.bytes, 64, 0xFFFFFFFFull, 4);
    patch("new_total_frames_zero", nb.bytes, 64, 0, 4);
    patch("new_channels_zero", nb.bytes, 70, 0, 2);
    patch("new_sample_rate_zero", nb.bytes, 72, 0, 4);
    patch("new_format_flags_all", nb.bytes, 54, 0xFFFF, 2);
    patch("old_total_frames_huge", ob.bytes, 24, 0xFFFFFFFFull, 4);
    patch("old_final_frame_blocks_huge", ob.bytes, 20, 0xFFFFFFFFull, 4);
    patch("old_header_bytes_huge", ob.bytes, 16, 0xFFFFFFFFull, 4);
    patch("old_flags_all", ob.bytes, 8, 0xFFFF, 2);
}
// ---- AAC (M2.6h): the example files of tests/support/aac_builder.hpp, cuts, patched headers and minimal inputs
void aac_seeds() {
    namespace aa = testsupport::aacb;
    Bytes adts_base;
    Bytes adif_base;
    aa::for_each_example([&](const std::string& name, const aa::Params& p) {
        const aa::Built f = aa::build(p);
        seed("fuzz_aac", name, f.bytes);
        seed("fuzz_open", "aac_" + name, f.bytes);
        if (name == "lc_44k_stereo") adts_base = f.bytes;
        if (name == "adif_cbr") adif_base = f.bytes;
    });
    const auto emit = [](const std::string& name, const Bytes& c) {
        seed("fuzz_aac", name, c);
        seed("fuzz_open", "aac_" + name, c);
    };
    const auto cut = [&](const std::string& name, const Bytes& whole, size_t at) {
        emit(name, Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(std::min(at, whole.size()))));
    };
    const auto patch = [&](const std::string& name, const Bytes& whole, size_t at, uint8_t value) {
        if (at >= whole.size()) return;
        Bytes c = whole;
        c[at] = static_cast<std::byte>(value);
        emit(name, c);
    };
    if (adts_base.empty() || adif_base.empty()) return;
    // minimal inputs
    seed("fuzz_config", "maps", mb::text("Maps =\nMap.Id3v2.AlbumArtist = TPE2, TXXX:ALBUMARTIST\nMap.VorbisComment.Comment = DESCRIPTION, Default\nMap.Info.Composer = IMUS\nMap.Id3v2.Mood = \"TXXX:a, b\"\nMap.Ape.Mood =\n"));
    seed("fuzz_config", "lists", mb::text("Id3v2Version = 4\nMp3.Read = Ape, Id3v2\nMp3.Write = Id3v2:create\nMp3.Remove = Ape\nMp3.Write.Comment = Id3v1:fallback\nMp3.Read.Lyrics = Lyrics3, Id3v2\n"));
    seed("fuzz_aac", "sync_only", Bytes{std::byte{0xFF}, std::byte{0xF1}});
    seed("fuzz_aac", "header_only", Bytes(adts_base.begin(), adts_base.begin() + 7));
    seed("fuzz_aac", "adif_magic_only", mb::text("ADIF"));
    seed("fuzz_aac", "adif_magic_and_zeros", mb::cat({mb::text("ADIF"), Bytes(60, std::byte{0})}));
    seed("fuzz_aac", "no_sync", Bytes(200, std::byte{0}));
    seed("fuzz_aac", "all_ff", Bytes(200, std::byte{0xFF}));
    seed("fuzz_aac", "junk_then_adts", mb::cat({Bytes(1000, std::byte{0x5A}), adts_base}));
    seed("fuzz_aac", "junk_then_adif", mb::cat({Bytes(1000, std::byte{0x5A}), adif_base}));
    seed("fuzz_aac", "id3_then_adts", mb::cat({mb::text("ID3"), Bytes{std::byte{3}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{4}}, Bytes(4, std::byte{0}), adts_base}));
    // cuts
    for (const size_t at : {size_t{1}, size_t{3}, size_t{6}, size_t{7}, size_t{8}, size_t{100}, adts_base.size() / 2, adts_base.size() - 1}) cut("adts_cut_" + std::to_string(at), adts_base, at);
    for (const size_t at : {size_t{2}, size_t{4}, size_t{8}, size_t{12}, size_t{20}, adif_base.size() / 2}) cut("adif_cut_" + std::to_string(at), adif_base, at);
    // bytes 1 to 6 of the first ADTS header patched (layer, sampling index, channels, frame length, buffer fullness, block count)
    patch("adts_layer_bits", adts_base, 1, 0xF7);
    patch("adts_protection_absent_0", adts_base, 1, 0xF0);
    patch("adts_rate_index_15", adts_base, 2, 0x3C);
    patch("adts_rate_index_13", adts_base, 2, 0x34);
    patch("adts_channel_config_0", adts_base, 2, 0x40);
    patch("adts_channel_config_7", adts_base, 3, 0xC0);
    patch("adts_length_zero", adts_base, 4, 0);
    patch("adts_length_small", adts_base, 4, 1);
    patch("adts_length_max", adts_base, 5, 0xFF);
    patch("adts_fullness_vbr", adts_base, 6, 0xFC);
    patch("adts_blocks_4", adts_base, 6, 0xFF);
    // the ADIF header patched
    patch("adif_magic_bad", adif_base, 3, 'X');
    patch("adif_flags_all", adif_base, 4, 0xFF);
    patch("adif_pce_count_16", adif_base, 8, 0xFF);
    patch("adif_bytes_ff", adif_base, 9, 0xFF);
}

// ---- Ogg (M2.6g): the example files of tests/support/ogg_builder.hpp, cuts, patched pages and minimal inputs
void ogg_seeds() {
    namespace ob = testsupport::oggb;
    Bytes first;
    ob::for_each_example([&](const std::string& name, const ob::FileSpec& spec) {
        const ob::File f = ob::build_file(spec);
        seed("fuzz_ogg", name, f.bytes);
        seed("fuzz_open", "ogg_" + name, f.bytes);
        if (name == "vorbis_lacing_cases") first = f.bytes;
    });
    ob::FileSpec spec;
    spec.links.push_back({ob::vorbis_spec()});
    const ob::File base = ob::build_file(spec);
    if (first.empty()) first = base.bytes;
    const auto emit = [](const std::string& name, const Bytes& c) {
        seed("fuzz_ogg", name, c);
        seed("fuzz_open", "ogg_" + name, c);
    };
    const auto cut = [&](const std::string& name, const Bytes& whole, size_t at) {
        emit(name, Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(std::min(at, whole.size()))));
    };
    const auto patch = [&](const std::string& name, const Bytes& whole, size_t at, uint64_t value, int n) {
        if (at + static_cast<size_t>(n) > whole.size()) return;
        Bytes c = whole;
        for (int i = 0; i < n; ++i) c[at + static_cast<size_t>(i)] = static_cast<std::byte>((value >> (8 * i)) & 0xFF);
        emit(name, c);
    };
    const Bytes& b = base.bytes;
    const size_t second = static_cast<size_t>(base.pages.at(1).offset);
    const size_t last = static_cast<size_t>(base.pages.back().offset);
    // minimal inputs
    seed("fuzz_ogg", "magic_only", mb::text("OggS"));
    seed("fuzz_ogg", "magic_and_zeros", mb::cat({mb::text("OggS"), Bytes(60, std::byte{0})}));
    seed("fuzz_ogg", "no_magic", Bytes(200, std::byte{0}));
    seed("fuzz_ogg", "junk_then_page", mb::cat({Bytes(1000, std::byte{0x5A}), b}));
    seed("fuzz_ogg", "junk_then_bytes_of_magic", mb::cat({mb::text("OggOggSOgg"), b}));
    // cuts
    cut("cut_in_magic", b, 3);
    cut("cut_in_header", b, 20);
    cut("cut_in_segment_table", b, 28);
    cut("cut_in_first_body", b, 60);
    cut("cut_end_of_first_page", b, second);
    cut("cut_in_second_page", b, second + 30);
    cut("cut_before_last_page", b, last);
    cut("cut_in_last_page", b, last + 40);
    cut("long_cut_in_middle", first, first.size() / 2);
    cut("long_cut_at_end_minus_one", first, first.size() - 1);
    // fields patched (the page header: version 4, flags 5, granule 6, serial 14, sequence 18, CRC 22, segment count 26)
    patch("version_1", b, 4, 1, 1);
    patch("flags_all", b, 5, 0xFF, 1);
    patch("flags_continued_first", b, 5, 0x01, 1);
    patch("flags_no_bos", b, 5, 0x00, 1);
    patch("granule_minus_one", b, 6, 0xFFFFFFFFull, 4);
    patch("granule_huge", b, 10, 0x7FFFFFFFull, 4);
    patch("serial_changed", b, 14, 0x12345678, 4);
    patch("sequence_huge", b, 18, 0xFFFFFFFFull, 4);
    patch("crc_bad", b, 22, 0xDEADBEEFull, 4);
    patch("segments_zero", b, 26, 0, 1);
    patch("segments_255", b, 26, 255, 1);
    patch("second_page_crc_bad", b, second + 22, 0x1, 4);
    patch("second_page_sequence_gap", b, second + 18, 77, 4);
    patch("second_page_continued", b, second + 5, 0x01, 1);
    patch("last_page_crc_bad", b, last + 22, 0x1, 4);
    patch("last_page_granule_minus_one", b, last + 6, 0xFFFFFFFFull, 4);
    patch("last_page_granule_huge", b, last + 10, 0x7FFFFFFFull, 4);
    patch("last_page_not_eos", b, last + 5, 0x00, 1);
    patch("vorbis_magic_broken", b, 28 + 1, 'x', 1);
    patch("vorbis_version_1", b, 28 + 7, 1, 4);
    patch("vorbis_channels_zero", b, 28 + 11, 0, 1);
    patch("vorbis_rate_zero", b, 28 + 12, 0, 4);
}
// ---- WavPack (M2.6f): the example files of tests/support/wavpack_builder.hpp, damaged files and minimal inputs
void wavpack_seeds() {
    namespace wvb = testsupport::wvb;
    wvb::for_each_example([](const std::string& name, const wvb::Params& params, const std::vector<std::string>&) {
        const wvb::Built b = wvb::build(params);
        seed("fuzz_wavpack", name, b.bytes);
        seed("fuzz_open", "wavpack_" + name, b.bytes);
    });
    const auto magic = [](const char* text) {
        Bytes b;
        for (const char* c = text; *c; ++c) b.push_back(static_cast<std::byte>(*c));
        return b;
    };
    const wvb::Built sb = wvb::build(wvb::Params{});
    wvb::Params mp;
    mp.sequences = 2;
    mp.channels = 3;
    mp.channel_info_auto = true;
    mp.info_size = 6;
    mp.md5 = true;
    mp.dsd = true;
    mp.dsd_shift = 2;
    mp.bits = 8;
    mp.checksum_bytes = 4;
    mp.flags.checksum = true;
    const wvb::Built rich = wvb::build(mp);
    const auto emit = [](const std::string& name, const Bytes& c) {
        seed("fuzz_wavpack", name, c);
        seed("fuzz_open", "wavpack_" + name, c);
    };
    const auto cut = [&](const std::string& name, const Bytes& whole, size_t at) {
        emit(name, Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(std::min(at, whole.size()))));
    };
    const auto patch = [&](const std::string& name, const Bytes& whole, size_t at, uint64_t value, int n) {
        Bytes c = whole;
        for (int i = 0; i < n; ++i) c[at + static_cast<size_t>(i)] = static_cast<std::byte>((value >> (8 * i)) & 0xFF);
        emit(name, c);
    };
    // minimal inputs
    seed("fuzz_wavpack", "magic_only", magic("wvpk"));
    seed("fuzz_wavpack", "magic_and_zeros", mb::cat({magic("wvpk"), Bytes(60, std::byte{0})}));
    seed("fuzz_wavpack", "no_magic", Bytes(200, std::byte{0}));
    seed("fuzz_wavpack", "junk_then_block", mb::cat({Bytes(1000, std::byte{0x5A}), sb.bytes}));
    // cuts: in the magic, in the header, in the first sub-block, at the end of the first block, in the second block
    const size_t first_end = static_cast<size_t>(sb.block_sizes.at(0));
    cut("cut_in_magic", sb.bytes, 3);
    cut("cut_in_header", sb.bytes, 20);
    cut("cut_behind_header", sb.bytes, wvb::kHeaderSize);
    cut("cut_in_subblock_header", sb.bytes, wvb::kHeaderSize + 1);
    cut("cut_in_subblock", sb.bytes, wvb::kHeaderSize + 20);
    cut("cut_end_of_first_block", sb.bytes, first_end);
    cut("cut_in_second_block", sb.bytes, first_end + 40);
    cut("rich_cut_in_header", rich.bytes, 28);
    cut("rich_cut_in_subblock", rich.bytes, wvb::kHeaderSize + 7);
    cut("rich_cut_end_of_first_block", rich.bytes, static_cast<size_t>(rich.block_sizes.at(0)));
    // fields patched (the header: ckSize 4, version 8, block index high 10, total samples high 11, total samples 12, block index 16, block samples 20, flags 24)
    patch("version_0401", sb.bytes, 8, 0x401, 2);
    patch("version_0411", sb.bytes, 8, 0x411, 2);
    patch("cksize_huge", sb.bytes, 4, 0xFFFFFFFFull, 4);
    patch("cksize_tiny", sb.bytes, 4, 24, 4);
    patch("cksize_below_header", sb.bytes, 4, 23, 4);
    patch("cksize_cuts_subblock", sb.bytes, 4, 30, 4);
    patch("block_samples_zero", sb.bytes, 20, 0, 4);
    patch("block_samples_huge", sb.bytes, 20, 0xFFFFFFFFull, 4);
    patch("total_samples_all_ones", sb.bytes, 12, 0xFFFFFFFFull, 4);
    patch("total_samples_high_byte", sb.bytes, 11, 0xFF, 1);
    patch("block_index_nonzero", sb.bytes, 16, 12345, 4);
    patch("block_index_high_byte", sb.bytes, 10, 0xFF, 1);
    patch("rate_index_15_without_subblock", sb.bytes, 24, (uint64_t{15} << 23) | (uint64_t{15} << 18) | (3u << 11) | 1, 4);
    patch("flags_all", sb.bytes, 24, 0xFFFFFFFFull, 4);
    patch("flags_none", sb.bytes, 24, 0, 4);
    patch("flags_dsd", sb.bytes, 24, 0x80000000ull | (3u << 11) | 1, 4);
    patch("flags_float", sb.bytes, 24, 0x80ull | (3u << 11) | 3, 4);
    patch("flags_hybrid", sb.bytes, 24, 0x08ull | (3u << 11) | 1, 4);
    patch("flags_mono", sb.bytes, 24, 0x04ull | (3u << 11) | 1, 4);
    patch("rich_flags_not_dsd", rich.bytes, 24, 0, 4);
    patch("rich_flags_mono", rich.bytes, 24, 0x04ull | (3u << 11), 4);
    // a sub-block whose size runs past the block, and the odd bit with a size of 0
    patch("subblock_size_past_block", sb.bytes, wvb::kHeaderSize + 1, 0xFF, 1);
    patch("subblock_large_past_block", sb.bytes, wvb::kHeaderSize, 0x8A, 1);
    patch("subblock_odd_size_zero", sb.bytes, wvb::kHeaderSize, 0x4A, 1);
    patch("rich_subblock_size_past_block", rich.bytes, wvb::kHeaderSize + 1, 0xFF, 1);
    patch("rich_subblock_odd_size_zero", rich.bytes, wvb::kHeaderSize, 0x4D, 1);
    // a correction-file block: the correction bitstream 0x0b without 0x0a
    wvb::Params wc;
    wc.bitstream_bytes = 0;
    wc.correction_bytes = 20;
    emit("correction_block", wvb::build(wc).bytes);
    wvb::Params wm;
    wm.bitstream_bytes = 0;
    wm.leading_meta_blocks = 2;
    emit("only_meta_blocks", wvb::build(wm).bytes);
}

}  // namespace

// fuzz_write: eight control bytes (edits, configuration, fault) and an MP3 of a given layout of its tags.
void write_seeds() {
    Bytes audio;
    {
        mb::FrameSpec s;
        audio = mb::cbr(12, s);
    }
    auto text_frame = [](const char* id, const std::string& value, int version) {
        Bytes data = ib::b({0});
        ib::put(data, ib::text(value));
        return ib::frame(id, data, 0, version);
    };
    auto v2 = [&](int version, uint8_t flags, size_t padding, const Bytes& footer = {}) {
        Bytes body = text_frame("TIT2", "Old title", version);
        ib::put(body, text_frame("TPE1", "Old artist", version));
        ib::put(body, text_frame("TALB", "Old album", version));
        return ib::tag_bytes(version, flags, body, padding, footer);
    };
    const Bytes footer10 = ib::b({'3', 'D', 'I', 4, 0, 0, 0, 0, 0, 0});
    const Bytes lyrics = mb::cat({mb::text("LYRICSBEGIN"), mb::text("some lyrics"), mb::text("LYRICSEND")});
    // an APE v2 tag of one item "Title" (a footer, no header: flags 0, as the files of the library mostly are) and a Lyrics3 v2 tag of one field
    const Bytes ape = [&] {
        const auto le32 = [](Bytes& b, uint32_t v) {
            for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
        };
        Bytes body;
        le32(body, 9);
        le32(body, 0);
        body = mb::cat({body, mb::text("Title"), Bytes{std::byte{0}}, mb::text("Ape title")});
        Bytes footer = mb::text("APETAGEX");
        le32(footer, 2000);
        le32(footer, static_cast<uint32_t>(body.size() + 32));
        le32(footer, 1);
        le32(footer, 0);
        footer.resize(footer.size() + 8, std::byte{0});
        return mb::cat({body, footer});
    }();
    // the six size digits count "LYRICSBEGIN" and the fields: 11 + 13 = 24 (the Lyrics3 v2 specification)
    const Bytes lyrics3v2 = mb::cat({mb::text("LYRICSBEGIN"), mb::text("LYR00005hello"), mb::text("000024"), mb::text("LYRICS200")});
    // the same item in an APE tag at the start that has a header and no footer (flags: a header, no footer, this is the header)
    const Bytes ape_header_only = [&] {
        Bytes header(ape.end() - 32, ape.end());
        header[23] = std::byte{0xE0};
        return mb::cat({header, Bytes(ape.begin(), ape.end() - 32)});
    }();
    const Bytes appended = v2(4, 0x10, 0, footer10);   // an ID3v2.4 tag behind the audio, found by its footer
    const std::vector<std::pair<std::string, Bytes>> layouts = {
        {"no_tag", audio},
        {"appended_v24", mb::cat({audio, appended})},
        {"v23_appended_v24_id3v1", mb::cat({v2(3, 0, 50), audio, appended, mb::id3v1()})},
        {"ape_header_only", mb::cat({ape_header_only, audio})},
        {"v23_tight", mb::cat({v2(3, 0, 0), audio})},
        {"v23_padding_100", mb::cat({v2(3, 0, 100), audio})},
        {"v23_padding_2000", mb::cat({v2(3, 0, 2000), audio})},
        {"v24_padding_300", mb::cat({v2(4, 0, 300), audio})},
        {"v24_footer", mb::cat({v2(4, 0x10, 0, footer10), audio})},
        {"v24_unsync", mb::cat({v2(4, 0x80, 64), audio})},
        {"v23_id3v1", mb::cat({v2(3, 0, 200), audio, mb::id3v1()})},
        {"no_tag_id3v1", mb::cat({audio, mb::id3v1()})},
        {"v23_ape_id3v1", mb::cat({v2(3, 0, 50), audio, mb::text("APETAGEX"), Bytes(24, std::byte{0}), mb::id3v1()})},
        {"v24_lyrics3_id3v1", mb::cat({v2(4, 0, 50), audio, lyrics, mb::id3v1()})},
        {"v23_damaged_size", mb::cat({mb::id3v2(40, false, 3), audio})},
        {"ape_id3v1", mb::cat({audio, ape, mb::id3v1()})},
        {"ape_lyrics3v2_id3v1", mb::cat({audio, ape, lyrics3v2, mb::id3v1()})},
    };
    for (const auto& [name, file] : layouts) seed("fuzz_open", "mpeg_tags_" + name, file);
    static const uint8_t masks[] = {0x01, 0x02, 0x06, 0x0B, 0x15, 0x20, 0x40, 0xFF};
    int n = 0;
    for (const auto& [name, file] : layouts) {
        for (size_t k = 0; k < 8; ++k, ++n) {
            Bytes control{std::byte{masks[k]}, static_cast<std::byte>(k & 3), static_cast<std::byte>(k * 7 + n),
                          static_cast<std::byte>(n * 5 + k), static_cast<std::byte>(n % 40), static_cast<std::byte>((n * 3 + 16 * (k % 5)) | 0x04),   // bits 2-3 of byte 5 not both clear: plan_mpeg_save
                          static_cast<std::byte>((n * 11) & 0xFF), static_cast<std::byte>(0)};
            seed("fuzz_write", name + "_" + std::to_string(k), mb::cat({control, file}));
        }
    }

    // the same layouts with bits 2-3 of byte 5 clear: plan_mpeg_tags over the changes per tag (make_tag_edits): byte 0 chooses what is done (set
    // Title, set a TXXX or, in an APE tag, "AG4Test", remove the first item, add ID3v1, add ID3v2.3, add ID3v2.4, remove the tag, add APE v2), byte 1 which tag
    static const uint8_t tag_masks[] = {0x01, 0x02, 0x04, 0x03, 0x08, 0x10, 0x20, 0x40, 0x07, 0x28, 0x7F, 0x80, 0x83};
    for (const auto& [name, file] : layouts) {
        for (size_t k = 0; k < sizeof tag_masks; ++k) {
            Bytes control{std::byte{tag_masks[k]}, static_cast<std::byte>(k % 3), static_cast<std::byte>(k * 7 + n),
                          static_cast<std::byte>(n * 5 + k), static_cast<std::byte>(n % 40), static_cast<std::byte>((n * 3 + 16 * (k % 5)) & ~0x0C),   // bits 2-3 of byte 5 clear: plan_mpeg_tags
                          static_cast<std::byte>((n * 11) & 0xFF), static_cast<std::byte>(0)};
            seed("fuzz_write", "tags_" + name + "_" + std::to_string(k), mb::cat({control, file}));
            ++n;
        }
    }

    // step 6 (6b.4): the field route of plan_mpeg_save (byte 5 bit 2 set), and the mixed route: bits 2-3
    // of byte 5 clear and bits 3-4 of byte 2 the place of the field calls (1 in front of the calls per tag, 2 behind them, 3 around them; 0x38 of bits 3-5 is
    // not the mixed route for MPEG input), bit 5 of byte 2 on every other mask (Date and TrackTotal among the field calls)
    for (const auto& [name, file] : layouts) {
        for (size_t k = 0; k < 8; ++k, ++n) {
            Bytes control{std::byte{masks[k]}, static_cast<std::byte>(k & 3), static_cast<std::byte>(((k * 7 + n) & 0xC7) | 0x08),
                          static_cast<std::byte>(n * 5 + k), static_cast<std::byte>(n % 40), static_cast<std::byte>((n * 3 + 16 * (k % 5)) | 0x04),
                          static_cast<std::byte>((n * 11) & 0xFF), static_cast<std::byte>(0)};
            seed("fuzz_write", "mpeg_diff_" + name + "_" + std::to_string(k), mb::cat({control, file}));
        }
        for (size_t k = 0; k < sizeof tag_masks; ++k) {
            for (unsigned place = 1; place <= 3; ++place, ++n) {
                const unsigned b2 = ((k * 7 + n) & 0xC1) | (place << 3) | ((k & 1) && place != 3 ? 0x20u : 0u);
                Bytes control{std::byte{tag_masks[k]}, static_cast<std::byte>(k % 3), static_cast<std::byte>(b2),
                              static_cast<std::byte>(n * 5 + k), static_cast<std::byte>(n % 40), static_cast<std::byte>((n * 3 + 16 * (k % 5)) & ~0x0C),
                              static_cast<std::byte>((n * 11) & 0xFF), static_cast<std::byte>(0)};
                seed("fuzz_write", "mpeg_mixed_" + name + "_" + std::to_string(k) + "_" + std::to_string(place), mb::cat({control, file}));
            }
        }
    }

    namespace apeb = testsupport::apeb;
    namespace wvb = testsupport::wvb;
    // step 7b: raw AAC files (8 ADTS, 4 ADIF) by the tags around their audio, on the per-tag route, the only one they have
    {
        namespace aacb = testsupport::aacb;
        const auto file = [&](bool adif, std::vector<aacb::TagSpec> front, std::vector<aacb::TagSpec> back, size_t junk = 0) {
            aacb::Params p;
            if (adif) p.adif = aacb::Adif{};
            p.front = std::move(front);
            p.back = std::move(back);
            p.gap_junk = junk;
            return aacb::build(p).bytes;
        };
        using T = aacb::TagSpec;
        std::vector<std::pair<std::string, Bytes>> files;
        for (const bool adif : {false, true}) {
            const std::string kind = adif ? "adif_" : "adts_";
            files.emplace_back(kind + "plain", file(adif, {}, {}));
            files.emplace_back(kind + "all", file(adif, {T::id3v2(3, 64)}, {T::ape(), T::id3v1()}));
            files.emplace_back(kind + "id3v1_in_front_of_ape", file(adif, {}, {T::id3v1(), T::ape()}));
            files.emplace_back(kind + "ape_at_start_junk", file(adif, {T::id3v2(4), T::ape()}, {T::id3v1()}, 50));
        }
        files.emplace_back("adts_lyrics3", file(false, {}, {T::ape(), T::lyrics3v2(), T::id3v1()}));
        aacb::Params one;
        one.streams[0].frames = 1;
        files.emplace_back("adts_one_frame", aacb::build(one).bytes);
        aacb::Params inside;
        inside.streams[0].inside = {{4, T::id3v2(3)}};
        files.emplace_back("adts_id3v2_inside", aacb::build(inside).bytes);
        aacb::Params cut;
        cut.keep_last_frame = 30;
        cut.back = {T::id3v1()};
        files.emplace_back("adts_cut_frame", aacb::build(cut).bytes);
        for (const auto& v : testsupport::ttab::vectors())   // step 11: TTA files on the same route
            if (v.status.empty()) files.emplace_back("tta_" + v.name, v.file);
        for (const auto& v : testsupport::mpcb::vectors())   // step 12: Musepack files
            if (v.status.empty() && v.file.size() < 4096) files.emplace_back("mpc_" + v.name, v.file);
        for (const auto& [name, bytes] : files)
            for (size_t k = 0; k < sizeof tag_masks; ++k) {
                unsigned b2 = static_cast<unsigned>(k * 7 + n) & 0xC7;
                if ((b2 & 1) == 0 && ((b2 >> 1) & 3) == 2) b2 ^= 0x02;   // no UTF-16BE with ID3v2 version 3 (validate())
                Bytes control{std::byte{tag_masks[k]}, static_cast<std::byte>(k & 3), static_cast<std::byte>(b2), static_cast<std::byte>(n * 5 + k), static_cast<std::byte>(n % 40),
                              static_cast<std::byte>((n * 3 + 16 * (k % 5)) & ~0x0C), static_cast<std::byte>((n * 11) & 0xFF), static_cast<std::byte>(0)};
                seed("fuzz_write", "aac_" + name + "_" + std::to_string(k), mb::cat({control, bytes}));
                ++n;
            }
    }
    // step 8a: the inputs of the reference, each layout with and without its ilst, on the per-tag route, the only one they have; bits 5 to 7 of the bytes 2 and 3 in turn
    // (a picture, a new ilst, the further calls)
    for (const auto& [name, bytes] : testsupport::mp4v::vectors().inputs)
        for (size_t k = 0; k < sizeof tag_masks; k += 2) {
            const unsigned pads = static_cast<unsigned>(n) & 3;   // the class of the maximum padding
            Bytes control{std::byte{tag_masks[(k + n) % sizeof tag_masks]}, static_cast<std::byte>(n), static_cast<std::byte>((n * 0x20) & 0xE0),
                          static_cast<std::byte>((n * 0x40 + n % 3 + 16 * (k & 1)) & 0xF3), static_cast<std::byte>(n % 40), static_cast<std::byte>(pads | (16 * (n % 5))),
                          static_cast<std::byte>((n * 11) & 0xFF), static_cast<std::byte>(0)};
            seed("fuzz_write", "mp4_" + name + "_" + std::to_string(k), mb::cat({control, bytes}));
            ++n;
        }
    // step 8b: the files of the other metadata: each tag of the file changed, removed and refilled (byte 1 chooses it), and new tags of every kind, with and without the removal
    // of all; bit 6 of byte 3 adds the further calls of every kind
    // step 8c: the fragmented files with the same calls
    for (const testsupport::mp4v::Vectors8b* v : {&testsupport::mp4v::vectors_8b(), &testsupport::mp4v::vectors_8c()})
    for (const auto& [name, bytes] : v->inputs) {
        static const uint8_t calls[][3] = {{0x03, 0, 0x08}, {0x01, 1, 0x48}, {0x04, 2, 0x88}, {0x40, 0, 0x08}, {0x40, 1, 0x08}, {0x00, 0x00, 0x10}, {0x00, 0xDC, 0x50}, {0x00, 0xAD, 0x10}, {0x00, 0xE1, 0x10}};
        for (size_t k = 0; k < std::size(calls); ++k, ++n) {
            Bytes control{std::byte{calls[k][0]}, std::byte{calls[k][1]}, std::byte{calls[k][2]}, static_cast<std::byte>((n * 0x40 + n % 3 + 16 * (k & 1)) & 0x73),
                          static_cast<std::byte>(n % 40), static_cast<std::byte>((n & 3) | (16 * (n % 5))), static_cast<std::byte>((n * 11) & 0xFF), static_cast<std::byte>(0)};
            seed("fuzz_write", (v == &testsupport::mp4v::vectors_8b() ? "mp4_8b_" : "mp4_8c_") + name + "_" + std::to_string(k), mb::cat({control, bytes}));
        }
    }
    // step 9: the Ogg files of the reference: the comment changed, removed, refilled, with a picture; the pictures of FLAC streams; tags around the pages
    for (const auto& [name, bytes] : testsupport::oggv::vectors().inputs) {
        static const uint8_t calls[][4] = {{0x03, 0, 0x00, 0x00}, {0x04, 0, 0x40, 0x00}, {0x40, 0, 0x00, 0x00}, {0x00, 0x14, 0x00, 0x80}, {0x00, 0x7C, 0x00, 0x80}, {0x01, 0x48, 0x00, 0x80},
                                           {0x04, 1, 0xC0, 0x00}, {0x98, 0x00, 0x40, 0x40}, {0x00, 0x04, 0x20, 0xC0}};
        for (size_t k = 0; k < std::size(calls); ++k, ++n) {
            Bytes control{std::byte{calls[k][0]}, std::byte{calls[k][1]}, std::byte{calls[k][2]}, static_cast<std::byte>(calls[k][3] | (n % 3 + 16 * (k & 1))),
                          static_cast<std::byte>(n % 40), static_cast<std::byte>((n & 3) | (16 * (n % 5))), static_cast<std::byte>((n * 11) & 0xFF), static_cast<std::byte>(0)};
            seed("fuzz_write", "ogg_" + name + "_" + std::to_string(k), mb::cat({control, bytes}));
        }
    }
    // step 10: the ASF files of the reference with twelve sets of calls each; every third with new tags around the objects
    for (const auto& [name, bytes] : testsupport::asfv::vectors().inputs)
        for (unsigned k = 0; k < 12; ++k, ++n) {
            Bytes control{static_cast<std::byte>(k % 3 == 0 ? 0x98 : 0x01), static_cast<std::byte>(n * 37), static_cast<std::byte>(k % 3 == 0 ? 0x00 : 0x20), static_cast<std::byte>(n % 3 + 16 * (k & 1)),
                          static_cast<std::byte>(n % 40), static_cast<std::byte>((n & 3) | (16 * (n % 5))), static_cast<std::byte>((n * 11) & 0xFF), static_cast<std::byte>(0)};
            seed("fuzz_write", "asf_" + name + "_" + std::to_string(k), mb::cat({control, bytes}));
        }
    // step 7a: Monkey's Audio and WavPack files by the tags around their audio, and with the audio or a header part cut off: the field route (byte 5 bit 2 set),
    // the per-tag route (bits 2-3 clear) and the mixed route (bits 3-4 of byte 2 the place of the field calls)
    {
        uint64_t tag_size = 0;
        const Bytes ape_v2 = apeb::detail::ape_tag_bytes(apeb::Spec{}, tag_size);
        apeb::Spec old;
        old.ape_version = 1000;
        const Bytes ape_v1 = apeb::detail::ape_tag_bytes(old, tag_size);
        const Bytes v1 = mb::id3v1(), v2 = apeb::id3v2_tag(64);
        const auto cut = [](Bytes b, size_t n) {
            b.resize(b.size() - n);
            return b;
        };
        const Bytes ape = apeb::build(apeb::Spec{}).bytes, wv = wvb::build(wvb::Params{}).bytes;
        for (const auto& [kind, audio] : {std::pair<std::string, Bytes>{"ape", ape}, std::pair<std::string, Bytes>{"wv", wv}}) {
            const std::vector<std::pair<std::string, Bytes>> files = {
                {"plain", audio},
                {"apev2", mb::cat({audio, ape_v2})},
                {"apev1_id3v1", mb::cat({audio, ape_v1, v1})},
                {"id3v1", mb::cat({audio, v1})},
                {"id3v2_apev2_id3v1", mb::cat({v2, audio, ape_v2, v1})},
                {"apev2_twice", mb::cat({audio, ape_v2, ape_v2})},
                {"cut_audio_apev2", mb::cat({cut(audio, 20), ape_v2})},
                {"cut_header", Bytes(audio.begin(), audio.begin() + (kind == "ape" ? 80 : 40))},
            };
            for (const auto& [name, file] : files) {
                const auto put = [&](const std::string& route, uint8_t mask, size_t k, unsigned b2, unsigned route_bits) {
                    if ((b2 & 1) == 0 && ((b2 >> 1) & 3) == 2) b2 ^= 0x02;   // no UTF-16BE with ID3v2 version 3 (validate())
                    Bytes control{std::byte{mask}, static_cast<std::byte>(k & 3), static_cast<std::byte>(b2), static_cast<std::byte>(n * 5 + k), static_cast<std::byte>(n % 40),
                                  static_cast<std::byte>(((n * 3 + 16 * (k % 5)) & ~0x0C) | route_bits), static_cast<std::byte>((n * 11) & 0xFF), static_cast<std::byte>(0)};
                    seed("fuzz_write", kind + "_" + route + "_" + name + "_" + std::to_string(k) + "_" + std::to_string((b2 >> 3) & 3), mb::cat({control, file}));
                    ++n;
                };
                for (size_t k = 0; k < 8; ++k) put("fields", masks[k], k, static_cast<unsigned>(k * 7 + n) & 0x07, 0x04);
                for (size_t k = 0; k < sizeof tag_masks; ++k) {
                    put("tags", tag_masks[k], k, static_cast<unsigned>(k * 7 + n) & 0xC7, 0);
                    for (unsigned place = 1; place <= 3; ++place) put("mixed", tag_masks[k], k, (static_cast<unsigned>(k * 7 + n) & 0xC7) | (place << 3) | ((k & 1) ? 0x20u : 0u), 0);
                }
            }
        }
    }

    // FLAC files of the builder, by the layout of their metadata blocks, with the same control blocks
    {
        fb::StreamSpec spec;
        spec.total_samples = 600;
        spec.block_size = 200;
        const fb::Audio a = fb::audio(spec);
        const fb::Block comment = fb::vorbis_comment("AG4 test", {"TITLE=Old title", "ARTIST=Old artist", "ALBUM=Old album", "TRACKNUMBER=3", "DATE=1999"});
        const fb::Block aliases = fb::vorbis_comment("AG4 test", {"ARTIST=One", "ARTIST=Two", "ALBUM ARTIST=Va", "TOTALTRACKS=9", "TRACKNUMBER=3/12", "YEAR=2001",
                                                                  "DESCRIPTION=note", "UNKNOWN=kept"});
        const Bytes png = {std::byte{0x89}, std::byte{'P'}, std::byte{'N'}, std::byte{'G'}, std::byte{0x0D}, std::byte{0x0A}, std::byte{0x1A}, std::byte{0x0A}};
        const fb::Block pic = fb::picture(3, "image/png", "front", 10, 10, 24, 0, png);
        const fb::Block seek = fb::seektable({{0, 0, 200}, {200, 400, 200}, fb::placeholder_seek_point()});
        const std::vector<std::pair<std::string, std::vector<fb::Block>>> layouts = {
            {"streaminfo_only", {}},
            {"comment_padding_300", {comment, fb::padding(300)}},
            {"comment_padding_6", {comment, fb::padding(6)}},
            {"comment_last", {comment}},
            {"aliases_padding_20", {aliases, fb::padding(20)}},
            {"padding_only", {fb::padding(100)}},
            {"application_no_comment", {fb::application("ag4t", Bytes(10, std::byte{7}))}},
            {"several_paddings", {fb::padding(30), comment, fb::padding(10), fb::padding(50)}},
            {"seektable_picture_comment", {seek, pic, comment, fb::padding(64)}},
            {"comment_then_blocks", {comment, fb::application("ag4t", Bytes(10, std::byte{7})), fb::padding(40)}},
            {"damaged_comment", {fb::vorbis_comment("AG4 test", {"TITLE=T"}, 5), fb::padding(40)}},
        };
        int m = 0;
        for (const auto& [name, blocks] : layouts) {
            const Bytes file = fb::stream_of(a, blocks);
            for (size_t k = 0; k < 8; ++k, ++m) {
                Bytes control{std::byte{masks[k]}, static_cast<std::byte>(k & 3), static_cast<std::byte>(k * 7 + m),
                              static_cast<std::byte>(m * 5 + k), static_cast<std::byte>(m % 40), static_cast<std::byte>(m * 3 + 16 * (k % 5)),
                              static_cast<std::byte>((m * 11) & 0xFF), static_cast<std::byte>(0)};
                seed("fuzz_write", "flac_" + name + "_" + std::to_string(k), mb::cat({control, file}));
            }
        }

        // the same layouts and two more with bits 2-3 of byte 5 clear: plan_flac_tags over the changes per tag (make_tag_edits): a comment with padding
        // and a run of pictures, and an ID3v2 tag in front of the stream with an APE tag and an ID3v1 tag behind it
        std::vector<std::pair<std::string, Bytes>> files;
        for (const auto& [name, blocks] : layouts) files.emplace_back(name, fb::stream_of(a, blocks));
        files.emplace_back("comment_padding_pictures", fb::stream_of(a, {comment, pic, fb::padding(300)}));
        files.emplace_back("v2_front_ape_id3v1_behind", mb::cat({v2(3, 0, 100), fb::stream_of(a, {comment, fb::padding(64)}), ape, mb::id3v1()}));
        for (const auto& [name, file] : files) {
            for (size_t k = 0; k < sizeof tag_masks; ++k, ++m) {
                Bytes control{std::byte{tag_masks[k]}, static_cast<std::byte>(k % 3), static_cast<std::byte>(k * 7 + m),
                              static_cast<std::byte>(m * 5 + k), static_cast<std::byte>(m % 40), static_cast<std::byte>((m * 3 + 16 * (k % 5)) & ~0x0C),   // bits 2-3 of byte 5 clear: plan_flac_tags
                              static_cast<std::byte>((m * 11) & 0xFF), static_cast<std::byte>(0)};
                seed("fuzz_write", "flac_tags_" + name + "_" + std::to_string(k), mb::cat({control, file}));
            }
        }

        // step 6 (6a.4): the field route of plan_flac_save (byte 5 bit 2 set), and the mixed route: bits 2-3 of byte 5 clear and bits 3-4 of byte 2 the place of the field calls (1 in front of the calls per
        // tag, 2 behind them, 3 around them), bit 5 of byte 2 on every other mask (Date and TrackTotal among the field calls)
        for (const auto& [name, blocks] : layouts) {
            const Bytes file = fb::stream_of(a, blocks);
            for (size_t k = 0; k < 8; ++k, ++m) {
                Bytes control{std::byte{masks[k]}, static_cast<std::byte>(k & 3), static_cast<std::byte>(((k * 7 + m) & 0xC7) | 0x08),
                              static_cast<std::byte>(m * 5 + k), static_cast<std::byte>(m % 40), static_cast<std::byte>((m * 3 + 16 * (k % 5)) | 0x04),
                              static_cast<std::byte>((m * 11) & 0xFF), static_cast<std::byte>(0)};
                seed("fuzz_write", "flac_diff_" + name + "_" + std::to_string(k), mb::cat({control, file}));
            }
        }
        for (const auto& [name, file] : files) {
            for (size_t k = 0; k < sizeof tag_masks; ++k) {
                for (unsigned place = 1; place <= 3; ++place, ++m) {
                    const unsigned b2 = ((k * 7 + m) & 0xC1) | (place << 3) | ((k & 1) ? 0x20u : 0u);
                    Bytes control{std::byte{tag_masks[k]}, static_cast<std::byte>(k % 3), static_cast<std::byte>(b2),
                                  static_cast<std::byte>(m * 5 + k), static_cast<std::byte>(m % 40), static_cast<std::byte>((m * 3 + 16 * (k % 5)) & ~0x0C),
                                  static_cast<std::byte>((m * 11) & 0xFF), static_cast<std::byte>(0)};
                    seed("fuzz_write", "flac_mixed_" + name + "_" + std::to_string(k) + "_" + std::to_string(place), mb::cat({control, file}));
                }
            }
        }
    }

    // WAVE files of the builder, by the layout of their chunks, with the same control bytes
    {
        using rb::Form;
        const Bytes pcm = rb::pcm_payload(40, 2, 16, false, false);
        const Bytes pcm_be = rb::pcm_payload(20, 2, 16, true, false);
        const auto info = [](const std::vector<rb::Chunk>& c) { return rb::list("INFO", c); };
        const rb::Chunk info3 = info({rb::zstr("INAM", "Old title"), rb::zstr("IART", "Old artist"), rb::zstr("ICMT", "old")});
        const rb::Chunk info_be = rb::list("INFO", {rb::zstr("INAM", "Old title"), rb::zstr("IART", "Old artist")}, true);
        const rb::Chunk fmt = rb::fmt_pcm(2, 44100, 16);
        const rb::Chunk junk = rb::Chunk{"JUNK", Bytes(200, std::byte{0}), {}};
        const rb::Chunk small_junk = rb::Chunk{"JUNK", Bytes(8, std::byte{0}), {}};
        const Bytes tag3 = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'T'}), 0, 3), 100);
        const Bytes tag3_tight = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'T'}), 0, 3), 0);
        const rb::Chunk wavl = rb::list("wavl", {rb::data(Bytes(16, std::byte{1})), rb::slnt(5), rb::data(Bytes(16, std::byte{2}))});
        const rb::Chunk placeholder = rb::Chunk{"JUNK", Bytes(28, std::byte{0}), {}};
        const std::vector<std::pair<std::string, Bytes>> layouts = {
            {"info_junk", rb::file(Form::Riff, {fmt, info3, junk, rb::data(pcm)})},
            {"info_no_room", rb::file(Form::Riff, {fmt, info3, rb::data(pcm)})},
            {"info_small_junk", rb::file(Form::Riff, {fmt, info3, small_junk, rb::data(pcm)})},
            {"no_tags", rb::file(Form::Riff, {fmt, rb::data(pcm)})},
            {"id3_chunk", rb::file(Form::Riff, {fmt, rb::data(pcm), rb::id3(tag3)})},
            {"id3_tight", rb::file(Form::Riff, {fmt, rb::data(pcm), rb::id3(tag3_tight)})},
            {"id3_upper", rb::file(Form::Riff, {fmt, rb::data(pcm), rb::id3(tag3, true)})},
            {"id3_and_info", rb::file(Form::Riff, {fmt, info3, junk, rb::data(pcm), rb::id3(tag3)})},
            {"rifx_info", rb::file(Form::Rifx, {rb::fmt_pcm(2, 44100, 16, 1, true), info_be, rb::data(pcm_be)})},
            {"rifx_no_tags", rb::file(Form::Rifx, {rb::fmt_pcm(2, 44100, 16, 1, true), rb::data(pcm_be)})},
            {"rf64_ds64", rb::file(Form::Rf64, {rb::ds64(0, 160, 40), fmt, info3, junk, rb::data(pcm)})},
            {"rf64_no_tags", rb::file(Form::Rf64, {rb::ds64(0, 160, 40, {{"junk", 5}}), fmt, rb::data(pcm)})},
            {"bw64_info", rb::file(Form::Bw64, {rb::ds64(0, 160, 0), fmt, info3, rb::data(pcm)})},
            {"riff_placeholder", rb::file(Form::Riff, {placeholder, fmt, rb::data(pcm)})},
            {"trailing_id3v1", mb::cat({rb::file(Form::Riff, {fmt, info3, junk, rb::data(pcm)}), mb::id3v1()})},
            {"wavl", rb::file(Form::Riff, {fmt, wavl})},
            {"junk_placeholder", rb::file(Form::Riff, {fmt, junk, rb::data(pcm)})},
            {"cset_1252", rb::file(Form::Riff, {fmt, rb::cset(1252), info3, junk, rb::data(pcm)})},
            {"cset_437", rb::file(Form::Riff, {fmt, rb::cset(437), info3, junk, rb::data(pcm)})},
            {"cset_utf8_id3_info", rb::file(Form::Riff, {fmt, rb::cset(65001), info3, rb::data(pcm), rb::id3(tag3)})},
            // K1: an ID3v2 tag in front of the form, the ID3v1 tag behind it
            {"front_tag", mb::cat({tag3, rb::file(Form::Riff, {fmt, rb::data(pcm)})})},
            {"front_tag_tight", mb::cat({tag3_tight, rb::file(Form::Riff, {fmt, rb::data(pcm)})})},
            {"front_tag_info", mb::cat({tag3, rb::file(Form::Riff, {fmt, info3, junk, rb::data(pcm)})})},
            {"front_tag_id3v1", mb::cat({tag3, rb::file(Form::Riff, {fmt, rb::data(pcm)}), mb::id3v1()})},
            {"front_tag_id3_chunk", mb::cat({tag3, rb::file(Form::Riff, {fmt, rb::data(pcm), rb::id3(tag3)})})},
            {"front_tag_all", mb::cat({tag3, rb::file(Form::Riff, {fmt, info3, junk, rb::data(pcm), rb::id3(tag3)}), mb::id3v1()})},
        };
        int m = 0;
        for (const auto& [name, file] : layouts) {
            for (size_t k = 0; k < 8; ++k, ++m) {
                Bytes control{std::byte{masks[k]}, static_cast<std::byte>(k & 3), static_cast<std::byte>(k * 7 + m),
                              static_cast<std::byte>(m * 5 + k), static_cast<std::byte>(m % 40), static_cast<std::byte>(m * 3 + 16 * (k % 5)),
                              static_cast<std::byte>((m * 11) & 0xFF), static_cast<std::byte>(0)};
                seed("fuzz_write", "wav_" + name + "_" + std::to_string(k), mb::cat({control, file}));
            }
        }

        // the same layouts and three more with bits 2-3 of byte 5 clear: plan_wav_tags over the changes per tag (make_tag_edits): a form with INFO, JUNK, an
        // `id3 ` chunk and `bext`; an RF64 file with INFO; an ID3v2 tag in front of the form with an APE tag and an ID3v1 tag behind it
        std::vector<std::pair<std::string, Bytes>> files = layouts;
        files.emplace_back("info_junk_id3_bext", rb::file(Form::Riff, {fmt, rb::bext(rb::BextSpec{}), info3, junk, rb::data(pcm), rb::id3(tag3)}));
        files.emplace_back("rf64_info_junk", rb::file(Form::Rf64, {rb::ds64(0, 160, 40), fmt, info3, junk, rb::data(pcm)}));
        files.emplace_back("v2_front_ape_id3v1_behind", mb::cat({tag3, rb::file(Form::Riff, {fmt, info3, junk, rb::data(pcm)}), ape, mb::id3v1()}));
        for (const auto& [name, file] : files) {
            for (size_t k = 0; k < sizeof tag_masks; ++k, ++m) {
                Bytes control{std::byte{tag_masks[k]}, static_cast<std::byte>(k % 3), static_cast<std::byte>(k * 7 + m),
                              static_cast<std::byte>(m * 5 + k), static_cast<std::byte>(m % 40), static_cast<std::byte>((m * 3 + 16 * (k % 5)) & ~0x0C),   // bits 2-3 of byte 5 clear: plan_wav_tags
                              static_cast<std::byte>((m * 11) & 0xFF), static_cast<std::byte>(0)};
                seed("fuzz_write", "wav_tags_" + name + "_" + std::to_string(k), mb::cat({control, file}));
            }
        }

        // step 6 (6c.4): the field route of plan_wav_save (byte 5 bit 2 set), and the mixed route: bits 2-3 of byte 5 clear and bits 3-4 of byte 2 the place of the field calls (1 in front of the calls per
        // tag, 2 behind them, 3 around them), bit 5 of byte 2 on every other mask (Date and TrackTotal among the field calls)
        for (const auto& [name, file] : layouts) {
            for (size_t k = 0; k < 8; ++k, ++m) {
                Bytes control{std::byte{masks[k]}, static_cast<std::byte>(k & 3), static_cast<std::byte>(((k * 7 + m) & 0xC7) | 0x08),
                              static_cast<std::byte>(m * 5 + k), static_cast<std::byte>(m % 40), static_cast<std::byte>((m * 3 + 16 * (k % 5)) | 0x04),
                              static_cast<std::byte>((m * 11) & 0xFF), static_cast<std::byte>(0)};
                seed("fuzz_write", "wav_diff_" + name + "_" + std::to_string(k), mb::cat({control, file}));
            }
        }
        for (const auto& [name, file] : files) {
            for (size_t k = 0; k < sizeof tag_masks; ++k) {
                for (unsigned place = 1; place <= 3; ++place, ++m) {
                    const unsigned b2 = ((k * 7 + m) & 0xC1) | (place << 3) | ((k & 1) ? 0x20u : 0u);
                    Bytes control{std::byte{tag_masks[k]}, static_cast<std::byte>(k % 3), static_cast<std::byte>(b2),
                                  static_cast<std::byte>(m * 5 + k), static_cast<std::byte>(m % 40), static_cast<std::byte>((m * 3 + 16 * (k % 5)) & ~0x0C),
                                  static_cast<std::byte>((m * 11) & 0xFF), static_cast<std::byte>(0)};
                    seed("fuzz_write", "wav_mixed_" + name + "_" + std::to_string(k) + "_" + std::to_string(place), mb::cat({control, file}));
                }
            }
        }
    }

    // AIFF and AIFF-C files of the builder, by the layout of their chunks, with the same control bytes
    {
        using rb::Form;
        const Bytes pcm = rb::pcm_payload(40, 2, 16, true, true);
        const rb::Chunk comm = rb::comm(2, 40, 16, 44100);
        const rb::Chunk ssnd = rb::ssnd(pcm);
        const rb::Chunk name = rb::text("NAME", "Old title");
        const rb::Chunk auth = rb::text("AUTH", "Old artist");
        const rb::Chunk anno = rb::text("ANNO", "old");
        const rb::Chunk copyright = rb::text("(c) ", "Old copy");
        const rb::Chunk junk = rb::Chunk{"JUNK", Bytes(200, std::byte{0}), {}};
        const rb::Chunk filler = rb::Chunk{"    ", Bytes(100, std::byte{0}), {}};
        const rb::Chunk comt = rb::comt({{1, 0, "first comment"}, {3, 0, "odd"}});
        const rb::Chunk comt_marker = rb::comt({{7, 2, "marked"}});
        const Bytes tag3 = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'T'}), 0, 3), 100);
        const Bytes tag3_tight = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'T'}), 0, 3), 0);
        const std::vector<std::pair<std::string, Bytes>> layouts = {
            {"text_junk", rb::file(Form::Aiff, {comm, name, auth, copyright, junk, ssnd})},
            {"text_no_room", rb::file(Form::Aiff, {comm, name, auth, ssnd})},
            {"text_filler", rb::file(Form::Aiff, {comm, name, auth, filler, ssnd})},
            {"no_tags", rb::file(Form::Aiff, {comm, ssnd})},
            {"filler_first", rb::file(Form::Aiff, {filler, comm, name, ssnd})},
            {"comt", rb::file(Form::Aiff, {comm, name, comt, junk, ssnd})},
            {"comt_anno", rb::file(Form::Aiff, {comm, comt, anno, ssnd})},
            {"comt_marker", rb::file(Form::Aiff, {comm, comt_marker, junk, ssnd})},
            {"two_runs", rb::file(Form::Aiff, {name, comm, auth, anno, ssnd})},
            {"second_name", rb::file(Form::Aiff, {comm, name, rb::text("NAME", "Second title"), ssnd})},
            {"second_comt", rb::file(Form::Aiff, {comm, comt, rb::text("ANNO", "x"), comt_marker, ssnd})},
            {"id3_chunk", rb::file(Form::Aiff, {comm, ssnd, rb::id3(tag3, true)})},
            {"id3_tight", rb::file(Form::Aiff, {comm, ssnd, rb::id3(tag3_tight, true)})},
            {"id3_lower", rb::file(Form::Aiff, {comm, ssnd, rb::id3(tag3, false)})},
            {"id3_and_text", rb::file(Form::Aiff, {comm, name, auth, junk, ssnd, rb::id3(tag3, true)})},
            {"aifc", rb::file(Form::Aifc, {rb::fver(), rb::comm_c(2, 40, 16, 44100, "NONE", "not compressed"), name, junk, ssnd})},
            // a form without SSND is valid with numSampleFrames 0 (the reader refuses frames and no SSND)
            {"no_ssnd", rb::file(Form::Aiff, {rb::comm(2, 0, 16, 44100), name, auth})},
            {"ssnd_first", rb::file(Form::Aiff, {ssnd, comm, name})},
            {"trailing_id3v1", mb::cat({rb::file(Form::Aiff, {comm, name, junk, ssnd}), mb::id3v1()})},
            // K1: an ID3v2 tag in front of the form, the ID3v1 tag behind it
            {"front_tag", mb::cat({tag3, rb::file(Form::Aiff, {comm, ssnd})})},
            {"front_tag_tight", mb::cat({tag3_tight, rb::file(Form::Aiff, {comm, ssnd})})},
            {"front_tag_text", mb::cat({tag3, rb::file(Form::Aiff, {comm, name, auth, junk, ssnd})})},
            {"front_tag_id3_chunk", mb::cat({tag3, rb::file(Form::Aiff, {comm, ssnd, rb::id3(tag3, true)})})},
            {"front_tag_all", mb::cat({tag3, rb::file(Form::Aiff, {comm, name, auth, junk, ssnd, rb::id3(tag3, true)}), mb::id3v1()})},
        };
        int m = 0;
        for (const auto& [layout, file] : layouts) {
            for (size_t k = 0; k < 8; ++k, ++m) {
                // the same control bytes as the WAVE seeds, with two corrections so that the configuration passes validate(): no UTF-16BE with ID3v2
                // version 3 (byte 2), and MaxPadding of 65536 (byte 5, bits 0-1 = 3): the other padding options default to 4096, so a smaller class
                // drops the input before the planner (as most of the earlier seeds are)
                uint8_t c2 = static_cast<uint8_t>(k * 7 + m);
                if ((c2 & 1) == 0 && ((c2 >> 1) & 3) == 2) c2 ^= 0x02;
                // bit 2 set: these seeds stay on the field route (plan_aiff_save), the per-tag route has its own seeds below
                const uint8_t c5 = static_cast<uint8_t>(((m * 3 + 16 * (k % 5)) & ~3) | 7);
                Bytes control{std::byte{masks[k]}, static_cast<std::byte>(k & 3), static_cast<std::byte>(c2),
                              static_cast<std::byte>(m * 5 + k), static_cast<std::byte>(m % 40), static_cast<std::byte>(c5),
                              static_cast<std::byte>((m * 11) & 0xFF), static_cast<std::byte>(0)};
                seed("fuzz_write", "aiff_" + layout + "_" + std::to_string(k), mb::cat({control, file}));
            }
        }

        // the same layouts and five more with bits 2-3 of byte 5 clear: plan_aiff_tags over the changes per tag (make_tag_edits): two runs split by an APPL
        // chunk with a COMT and JUNK; a further NAME; an `ID3 ` chunk between two runs; an AIFF-C file with text; an ID3v2 tag in front of the form with an APE
        // tag and an ID3v1 tag behind it
        const rb::Chunk appl = rb::Chunk{"APPL", Bytes(8, std::byte{1}), {}};
        std::vector<std::pair<std::string, Bytes>> files = layouts;
        files.emplace_back("two_runs_comt_junk", rb::file(Form::Aiff, {comm, name, comt, junk, appl, auth, anno, ssnd}));
        files.emplace_back("further_name", rb::file(Form::Aiff, {comm, name, appl, rb::text("NAME", "Further title"), appl, auth, ssnd}));
        files.emplace_back("id3_between_runs", rb::file(Form::Aiff, {comm, name, rb::id3(tag3, true), anno, ssnd}));
        files.emplace_back("aifc_text", rb::file(Form::Aifc, {rb::fver(), rb::comm_c(2, 40, 16, 44100, "NONE", "not compressed"), name, comt, junk, ssnd}));
        files.emplace_back("v2_front_ape_id3v1_behind", mb::cat({tag3, rb::file(Form::Aiff, {comm, name, auth, junk, ssnd}), ape, mb::id3v1()}));
        for (const auto& [layout, file] : files) {
            for (size_t k = 0; k < sizeof tag_masks; ++k, ++m) {
                uint8_t c2 = static_cast<uint8_t>(k * 7 + m);
                if ((c2 & 1) == 0 && ((c2 >> 1) & 3) == 2) c2 ^= 0x02;   // no UTF-16BE with ID3v2 version 3 (validate())
                const uint8_t c5 = static_cast<uint8_t>(((m * 3 + 16 * (k % 5)) & ~0x0F) | 3);   // bits 2-3 clear: plan_aiff_tags; MaxPadding of 65536
                Bytes control{std::byte{tag_masks[k]}, static_cast<std::byte>(k % 3), static_cast<std::byte>(c2),
                              static_cast<std::byte>(m * 5 + k), static_cast<std::byte>(m % 40), static_cast<std::byte>(c5),
                              static_cast<std::byte>((m * 11) & 0xFF), static_cast<std::byte>(0)};
                seed("fuzz_write", "aiff_tags_" + layout + "_" + std::to_string(k), mb::cat({control, file}));
            }
        }

        // step 6 (6d.4): the field route of plan_aiff_save
        // (byte 5 bit 2 set), and the mixed route: bits 2-3 of byte 5 clear and bits 3-4 of byte 2 the place of the field
        // calls (1 in front of the calls per tag, 2 behind them, 3 around them), bit 5 of byte 2 on every other mask.  Two layouts more where a rewritten run can
        // join the run behind it: no room between the runs (the join of the field path in a rebuild with PaddingRiff 0, byte 4 = 0 on every 40th seed and k = 0)
        std::vector<std::pair<std::string, Bytes>> diff_files = files;
        diff_files.emplace_back("join_no_room", rb::file(Form::Aiff, {comm, rb::text("NAME", "abc"), rb::Chunk{"JUNK", Bytes{}, {}}, anno, ssnd}));
        diff_files.emplace_back("join_room_4", rb::file(Form::Aiff, {comm, rb::text("NAME", "abc"), rb::Chunk{"JUNK", Bytes(4, std::byte{0}), {}}, auth, comt, ssnd}));
        for (const auto& [layout, file] : diff_files) {
            for (size_t k = 0; k < 8; ++k, ++m) {
                uint8_t c2 = static_cast<uint8_t>(((k * 7 + m) & 0xC7) | 0x08);
                if ((c2 & 1) == 0 && ((c2 >> 1) & 3) == 2) c2 ^= 0x02;   // no UTF-16BE with ID3v2 version 3 (validate())
                const uint8_t c5 = static_cast<uint8_t>(((m * 3 + 16 * (k % 5)) & ~3) | 7);   // bit 2 set: the field route; MaxPadding of 65536
                Bytes control{std::byte{masks[k]}, static_cast<std::byte>(k & 3), static_cast<std::byte>(c2), static_cast<std::byte>(m * 5 + k),
                              static_cast<std::byte>(k == 0 ? 0 : m % 40), static_cast<std::byte>(c5), static_cast<std::byte>((m * 11) & 0xFF), static_cast<std::byte>(0)};
                seed("fuzz_write", "aiff_diff_" + layout + "_" + std::to_string(k), mb::cat({control, file}));
            }
        }
        for (const auto& [layout, file] : diff_files) {
            for (size_t k = 0; k < sizeof tag_masks; ++k) {
                for (unsigned place = 1; place <= 3; ++place, ++m) {
                    uint8_t c2 = static_cast<uint8_t>(((k * 7 + m) & 0xC1) | (place << 3) | ((k & 1) ? 0x20u : 0u));
                    if ((c2 & 1) == 0 && ((c2 >> 1) & 3) == 2) c2 ^= 0x02;
                    const uint8_t c5 = static_cast<uint8_t>(((m * 3 + 16 * (k % 5)) & ~0x0F) | 3);   // bits 2-3 clear: plan_aiff_tags; MaxPadding of 65536
                    Bytes control{std::byte{tag_masks[k]}, static_cast<std::byte>(k % 3), static_cast<std::byte>(c2), static_cast<std::byte>(m * 5 + k),
                                  static_cast<std::byte>(m % 40), static_cast<std::byte>(c5), static_cast<std::byte>((m * 11) & 0xFF), static_cast<std::byte>(0)};
                    seed("fuzz_write", "aiff_mixed_" + layout + "_" + std::to_string(k) + "_" + std::to_string(place), mb::cat({control, file}));
                }
            }
        }
    }

    // step 5, the pictures: files with an APIC, an APE cover item or a run of PICTURE blocks in each container, and files where a picture goes into a new tag,
    // on the per-tag route (bits 2-3 of byte 5 clear; bits 0-1 = 3: MaxPadding of 65536) with bit 6 (add) and bit 7 (remove) of byte 2 (make_tag_edits)
    {
        using rb::Form;
        // a PNG of 1 x 1 pixels in RGBA (67 bytes: the signature, IHDR, IDAT, IEND; the CRCs checked with zlib), the picture of fuzz_png()
        const Bytes png = ib::b({0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
                                 0x08, 0x06, 0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00, 0x00, 0x00, 0x0A, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0x00, 0x01, 0x00, 0x00,
                                 0x05, 0x00, 0x01, 0x0D, 0x0A, 0x2D, 0xB4, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82});
        // APIC in ISO-8859-1 (ID3v2.3.0 4.15, ID3v2.4.0 4.14)
        const auto apic = [&](int version, const char* description) {
            return ib::frame("APIC", mb::cat({ib::b({0}), mb::text("image/png"), ib::b({0, 3}), mb::text(description), ib::b({0}), png}), 0, version);
        };
        const auto v2_with_picture = [&](int version, size_t padding) {
            Bytes body = text_frame("TIT2", "Old title", version);
            ib::put(body, apic(version, "front"));
            return ib::tag_bytes(version, 0, body, padding);
        };
        std::string cover_value = "back.png";
        cover_value.push_back('\0');
        for (const std::byte b : png) cover_value.push_back(static_cast<char>(b));
        const Bytes ape_cover = ::ape({{"Cover Art (Back)", cover_value}}, false, 2000, 2);   // a binary item (flags bits 2-1 = 01)
        const fb::Block comment = fb::vorbis_comment("AG4 test", {"TITLE=Old title"});
        const auto picture = [&](uint32_t type, const char* description) { return fb::picture(type, "image/png", description, 1, 1, 32, 0, png); };
        fb::StreamSpec spec;
        spec.total_samples = 600;
        spec.block_size = 200;
        const fb::Audio a = fb::audio(spec);
        const rb::Chunk fmt = rb::fmt_pcm(2, 44100, 16);
        const Bytes pcm = rb::pcm_payload(40, 2, 16, false, false);
        const Bytes pcm_be = rb::pcm_payload(40, 2, 16, true, true);
        const std::vector<std::pair<std::string, Bytes>> files = {
            {"mp3_apic_ape_cover", mb::cat({v2_with_picture(3, 200), audio, ape_cover, mb::id3v1()})},
            {"mp3_v24_apic_tight", mb::cat({v2_with_picture(4, 0), audio})},
            {"mp3_no_tag", audio},
            {"flac_run_of_three", fb::stream_of(a, {comment, picture(3, "a"), picture(4, "b"), picture(0, "c"), fb::padding(300)})},
            {"flac_run_no_padding", fb::stream_of(a, {picture(3, "a"), comment})},
            {"flac_two_runs", fb::stream_of(a, {picture(3, "a"), comment, picture(4, "b"), fb::padding(40)})},
            {"flac_no_run", fb::stream_of(a, {comment, fb::padding(300)})},
            {"wav_id3_apic_front_apic", mb::cat({v2_with_picture(3, 50), rb::file(Form::Riff, {fmt, rb::data(pcm), rb::id3(v2_with_picture(3, 100))})})},
            {"wav_no_id3", rb::file(Form::Riff, {fmt, rb::data(pcm)})},
            {"aiff_id3_apic", rb::file(Form::Aiff, {rb::comm(2, 40, 16, 44100), rb::ssnd(pcm_be), rb::id3(v2_with_picture(4, 100), true)})},
            {"aiff_no_id3", rb::file(Form::Aiff, {rb::comm(2, 40, 16, 44100), rb::text("NAME", "Old title"), rb::ssnd(pcm_be)})},
        };
        static const uint8_t picture_masks[] = {0x00, 0x04, 0x01, 0x10, 0x30, 0x80, 0x08};
        static const uint8_t picture_bits[] = {0x40, 0x80, 0xC0};
        int m = 0;
        for (const auto& [name, file] : files) {
            for (size_t k = 0; k < sizeof picture_masks; ++k) {
                for (size_t b = 0; b < sizeof picture_bits; ++b, ++m) {
                    // byte 2: ID3v2.3 (bit 0 clear) in ISO-8859-1 (bits 1-2 clear), the picture bits; byte 5: the per-tag route, MaxPadding of 65536
                    Bytes control{std::byte{picture_masks[k]}, static_cast<std::byte>(m % 5), std::byte{picture_bits[b]}, static_cast<std::byte>(m * 5 + k),
                                  static_cast<std::byte>(m % 40), static_cast<std::byte>(((m * 3 + 16 * (k % 5)) & ~0x0F) | 3), static_cast<std::byte>((m * 11) & 0xFF),
                                  static_cast<std::byte>(0)};
                    seed("fuzz_write", "pictures_" + name + "_" + std::to_string(k) + "_" + std::to_string(b), mb::cat({control, file}));
                }
            }
        }
        // the caller decides (A5 to A9 and B1): the same files, and those of an APE tag with empty items and of a comment with a picture field; bits 6 and 7 of byte 3
        std::vector<std::pair<std::string, Bytes>> decided = files;
        decided.emplace_back("mp3_ape_empty_items", mb::cat({audio, ::ape({{"Album", ""}, {"Title", "Old"}, {"Track", "/12"}}, false, 2000), mb::id3v1()}));
        decided.emplace_back("mp3_ape1", mb::cat({audio, ::ape({{"Title", "Old"}}, false, 1000), mb::id3v1()}));
        decided.emplace_back("flac_picture_field", fb::stream_of(a, {fb::vorbis_comment("AG4 test", {"TITLE=Old title", "METADATA_BLOCK_PICTURE=AAAA"}), fb::padding(300)}));
        static const uint8_t decided_masks[] = {0x00, 0x01, 0x90, 0x40, 0x04};
        static const uint8_t decided_calls[] = {0x00, 0x01, 0x04, 0x09, 0x10, 0x21, 0x40, 0x81};   // byte 1: bits 2-7 the calls, bit 0 the odd ones
        for (const auto& [name, file] : decided) {
            for (size_t k = 0; k < sizeof decided_masks; ++k) {
                for (size_t b = 0; b < sizeof decided_calls; ++b, ++m) {
                    const uint8_t route = static_cast<uint8_t>(b % 3 == 0 ? 0xC0 : b % 3 == 1 ? 0x40 : 0x80);
                    Bytes control{std::byte{decided_masks[k]}, std::byte{decided_calls[b]}, static_cast<std::byte>(k == 1 ? 0x08 : 0x00), static_cast<std::byte>(route | ((m * 5 + k) & 0x3F)),
                                  static_cast<std::byte>(m % 40), static_cast<std::byte>(((m * 3 + 16 * (k % 5)) & ~0x0F) | 3), static_cast<std::byte>((m * 11) & 0xFF),
                                  static_cast<std::byte>(0)};
                    seed("fuzz_write", "decided_" + name + "_" + std::to_string(k) + "_" + std::to_string(b), mb::cat({control, file}));
                }
            }
        }
        // A3 and A4: an APE tag at the start of each container, also beside one at the end, and an ID3v2 tag with a picture in front of a stream or a form
        const Bytes start = ::ape({{"Title", "Start"}, {"Track", "1/9"}}, true, 2000), end = ::ape({{"Title", "End"}}, false, 2000);
        const Bytes flac = fb::stream_of(a, {comment, picture(3, "a"), fb::padding(300)});
        const Bytes wav = rb::file(Form::Riff, {fmt, rb::data(pcm)});
        const Bytes aiff = rb::file(Form::Aiff, {rb::comm(2, 40, 16, 44100), rb::ssnd(pcm_be)});
        const Bytes monkey = testsupport::apeb::build(testsupport::apeb::Spec{}).bytes, wavpack = testsupport::wvb::build(testsupport::wvb::Params{}).bytes;
        const Bytes adts = testsupport::aacb::build(testsupport::aacb::Params{}).bytes;
        std::vector<std::pair<std::string, Bytes>> front = {
            {"mp3_ape_start_and_end", mb::cat({start, audio, end, mb::id3v1()})},
            {"mp3_v2_ape_start", mb::cat({v2_with_picture(3, 100), start, audio})},
            {"flac_v2_picture", mb::cat({v2_with_picture(3, 100), flac})},
            {"flac_v24_tight_ape_end", mb::cat({v2_with_picture(4, 0), flac, end})},
            {"wav_v2_picture_ape_end", mb::cat({v2_with_picture(3, 100), wav, end})},
            {"aiff_v2_picture_ape_end", mb::cat({v2_with_picture(4, 100), aiff, end})},
        };
        for (const auto& [name, file] : {std::pair<std::string, Bytes>{"flac", flac}, std::pair<std::string, Bytes>{"wav", wav}, std::pair<std::string, Bytes>{"aiff", aiff},
                                         std::pair<std::string, Bytes>{"ape", monkey}, std::pair<std::string, Bytes>{"wv", wavpack}, std::pair<std::string, Bytes>{"adts", adts}})
            front.emplace_back(name + "_ape_start", mb::cat({start, file}));
        Bytes two_versions = start;   // the header says version 2, the footer version 1
        two_versions[start.size() - 32 + 8] = std::byte{0xE8};
        two_versions[start.size() - 32 + 9] = std::byte{0x03};
        front.emplace_back("mp3_ape_start_two_versions", mb::cat({two_versions, audio, end}));
        front.emplace_back("flac_ape_start_two_versions", mb::cat({two_versions, flac}));
        static const uint8_t front_masks[] = {0x00, 0x01, 0x04, 0x90, 0x30};
        static const uint8_t front_calls[] = {0x00, 0x01, 0x09, 0x21};
        for (const auto& [name, file] : front) {
            for (size_t k = 0; k < sizeof front_masks; ++k) {
                for (size_t b = 0; b < sizeof front_calls; ++b, ++m) {   // byte 2: the picture bits; byte 3: bits 6 and 7 the calls of "the caller decides"
                    Bytes control{std::byte{front_masks[k]}, std::byte{front_calls[b]}, static_cast<std::byte>(((b + k) % 4) << 6), static_cast<std::byte>((b % 4) << 6 | ((m * 5 + k) & 0x3F)),
                                  static_cast<std::byte>(m % 40), static_cast<std::byte>(((m * 3 + 16 * (k % 5)) & ~0x0F) | 3), static_cast<std::byte>((m * 11) & 0xFF),
                                  static_cast<std::byte>(0)};
                    seed("fuzz_write", "front_" + name + "_" + std::to_string(k) + "_" + std::to_string(b), mb::cat({control, file}));
                }
            }
        }
        // A2: new tags around a FLAC stream and behind a WAV or AIFF form (bit 7 of byte 3; bits 2-7 of byte 1 the types, add_new_outer_tags)
        const Bytes flac_plain = fb::stream_of(a, {comment, fb::padding(300)});
        Bytes odd_wav = rb::file(Form::Riff, {fmt, rb::data(pcm), rb::Chunk{"XTRA", Bytes(7), {}}});
        odd_wav.resize(odd_wav.size() - 1);   // the pad byte of the last chunk is missing
        const Bytes text_aiff = rb::file(Form::Aiff, {rb::comm(2, 40, 16, 44100), rb::text("NAME", "Old title"), rb::ssnd(pcm_be)});
        std::vector<std::pair<std::string, Bytes>> outer = {{"flac_cut", Bytes(flac_plain.begin(), flac_plain.end() - 5)}, {"wav_odd", odd_wav}};
        for (const auto& [name, file] : {std::pair<std::string, Bytes>{"flac", flac_plain}, std::pair<std::string, Bytes>{"wav", wav}, std::pair<std::string, Bytes>{"aiff", text_aiff}}) {
            outer.emplace_back(name, file);
            outer.emplace_back(name + "_v1", mb::cat({file, mb::id3v1()}));
            outer.emplace_back(name + "_v2_ape", mb::cat({v2_with_picture(3, 100), file, end}));
            outer.emplace_back(name + "_junk", mb::cat({file, Bytes(40, std::byte{0x37})}));
        }
        static const uint8_t outer_types[] = {0x00, 0x01, 0x02, 0x04, 0x08, 0x13, 0x3F, 0x15};
        static const uint8_t outer_masks[] = {0x00, 0x01, 0x40, 0x90};
        for (const auto& [name, file] : outer) {
            for (size_t k = 0; k < sizeof outer_types; ++k) {
                for (size_t b = 0; b < sizeof outer_masks; ++b, ++m) {
                    Bytes control{std::byte{outer_masks[b]}, static_cast<std::byte>(outer_types[k] << 2 | (m % 4)), static_cast<std::byte>(k % 2 << 6 | (b == 1 ? 0x08 : 0)),
                                  static_cast<std::byte>(0x80 | ((m * 5 + k) & 0x3F)), static_cast<std::byte>(m % 40), static_cast<std::byte>(((m * 3 + 16 * (k % 5)) & ~0x0F) | 3),
                                  static_cast<std::byte>((m * 11) & 0xFF), static_cast<std::byte>(0)};
                    seed("fuzz_write", "outer_" + name + "_" + std::to_string(k) + "_" + std::to_string(b), mb::cat({control, file}));
                }
            }
        }
    }
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: ag4_make_seeds <directory> <tests/data/images>\n");
        return 2;
    }
    g_root = argv[1];
    mb::FrameSpec cd;
    mb::FrameSpec mono22;
    mono22.version = 2;
    mono22.kbps = 64;
    mono22.sample_rate = 22050;
    mono22.mode = 3;
    mb::XingSpec x;
    x.frames = 40;
    const Bytes vbr_audio = mb::vbr({128, 160, 192, 128, 320, 64, 128, 160, 192, 128, 320, 64, 128, 160, 192, 128, 320, 64, 128, 160}, cd);
    x.bytes = static_cast<uint32_t>(417 + vbr_audio.size());

    // ID3v2 frames of every kind the decoders know (the frames of the tests)
    const Bytes frames = mb::cat({
        ib::frame("TIT2", ib::b({3, 'T', 'i', 't', 'l', 'e'})),
        ib::frame("TPE1", ib::b({1, 0xFF, 0xFE, 'A', 0, 0, 0, 'B', 0})),
        ib::frame("TXXX", ib::b({0, 'd', 'e', 's', 'c', 0, 'v', 'a', 'l'})),
        ib::frame("COMM", ib::b({0, 'e', 'n', 'g', 0, 'c', 'o', 'm', 'm', 'e', 'n', 't'})),
        ib::frame("USLT", ib::b({0, 'e', 'n', 'g', 0, 'l', 'y', 'r', 'i', 'c', 's'})),
        ib::frame("WXXX", ib::b({0, 0, 'h', 't', 't', 'p', ':', '/', '/', 'x'})),
        ib::frame("APIC", ib::b({0, 'i', 'm', 'a', 'g', 'e', '/', 'p', 'n', 'g', 0, 3, 0, 0x89, 'P', 'N', 'G', 13, 10, 26, 10})),
        ib::frame("PCNT", ib::b({0, 0, 1, 0})),
        ib::frame("POPM", ib::b({'a', '@', 'b', 0, 200, 0, 0, 0, 7})),
        ib::frame("PRIV", ib::b({'o', 'w', 'n', 0, 1, 2, 3})),
        ib::frame("GEOB", ib::b({0, 't', '/', 'x', 0, 'f', 0, 'd', 0, 1, 2})),
        ib::frame("UFID", ib::b({'o', 0, 1, 2, 3})),
        ib::frame("CHAP", mb::cat({ib::b({'c', '1', 0, 0, 0, 0, 0, 0, 0, 3, 0xE8, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}),
                                   ib::frame("TIT2", ib::b({0, 'C', 'h'}))})),
        ib::frame("CTOC", mb::cat({ib::b({'t', 'o', 'c', 0, 3, 1, 'c', '1', 0}), ib::frame("TIT2", ib::b({0, 'T'}))})),
        ib::frame("SYLT", ib::b({0, 'e', 'n', 'g', 2, 1, 0, 'a', 0, 0, 0, 0, 1})),
    });
    const Bytes tag24 = ib::tag_bytes(4, 0, frames, 64);
    const Bytes tag23 = ib::tag_bytes(3, 0, mb::cat({ib::frame("TIT2", ib::b({0, 'T'}), 0, 3), ib::frame("APIC", ib::b({0, 'P', 'N', 'G', 0, 3, 0, 1, 2}), 0, 3)}), 16);
    const Bytes tag22 = ib::tag_bytes(2, 0, mb::cat({ib::frame22("TT2", ib::b({0, 'T'})), ib::frame22("PIC", ib::b({0, 'P', 'N', 'G', 3, 0, 1, 2}))}), 8);
    const Bytes compressed = ib::tag_bytes(4, 0, ib::frame("TIT2", ib::zlib_of_zeros(ib::b({0, 0, 0, 40}), 2), 0x0009), 0);
    const Bytes unsync = ib::tag_bytes(3, 0x80, mb::cat({ib::frame("TIT2", ib::b({0, 0xFF, 0x00, 0xE0}), 0, 3)}), 0);

    for (const auto& [name, data] : std::vector<std::pair<std::string, Bytes>>{
             {"cbr", mb::cbr(30, cd)},
             {"mono22", mb::cbr(30, mono22)},
             {"xing_vbr", mb::cat({mb::xing_frame(cd, x), vbr_audio})},
             {"vbri", mb::cat({mb::vbri_frame(cd, 1, 576, 75, static_cast<uint32_t>(417 + vbr_audio.size()), 20), vbr_audio})},
             {"tags_around", mb::cat({tag24, mb::junk(300), mb::cbr(30, cd), ape({{"Title", "t"}}, true, 2000), mb::id3v1()})},
             {"zeros_in_front", mb::cat({tag23, mb::zeros(20000), mb::cbr(20, cd)})},
             {"cut_last_frame", [&] { Bytes b = mb::cbr(30, cd); b.resize(b.size() - 100); return mb::cat({b, mb::id3v1()}); }()},
             {"lyrics3", mb::cat({mb::cbr(30, cd), lyrics3v2("IND00002" "00ETT00005Title"), mb::id3v1()})},
             {"riff_behind_tag", mb::cat({tag23, mb::text("RIFF"), mb::zeros(4), mb::text("WAVE"), mb::zeros(60)})},
         }) {
        seed("fuzz_mpeg", name, data);
        seed("fuzz_open", name, data);
    }
    for (const auto& [name, data] : std::vector<std::pair<std::string, Bytes>>{
             {"v24_frames", tag24}, {"v23", tag23}, {"v22", tag22}, {"compressed", compressed}, {"unsync", unsync}}) {
        seed("fuzz_id3v2", name, data);
        seed("fuzz_open", "tag_" + name, mb::cat({data, mb::cbr(20, cd)}));
    }
    // WAVE and AIFF forms of the builder (tests/support/riff_builder.hpp): every kind of file the reader tests make
    {
        using rb::Form;
        const auto pcm = [](size_t frames, uint16_t channels, uint16_t bits, bool be = false, bool aiff = false) {
            return rb::pcm_payload(frames, channels, bits, be, aiff);
        };
        rb::BextSpec bs;
        bs.description = "description";
        bs.originator = "originator";
        bs.coding_history = "A=PCM,F=48000,W=16,M=stereo\r\n";
        rb::CartSpec cs;
        cs.title = "title";
        cs.artist = "artist";
        cs.url = "http://example.org/";
        cs.tag_text = "text";
        const rb::Chunk info_list = rb::list("INFO", {rb::zstr("INAM", "Title"), rb::zstr("IART", std::string("Art\xE9st")), rb::zstr("ICMT", "c")});
        const Bytes id3tag = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'T'}), 0, 3), 0);
        const Bytes riff_pcm = rb::file(Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::data(pcm(40, 2, 16))});
        const std::vector<std::pair<std::string, Bytes>> wavs = {
            {"wav_pcm16", riff_pcm},
            {"wav_pcm8", rb::file(Form::Riff, {rb::fmt_pcm(1, 8000, 8), rb::data(pcm(40, 1, 8))})},
            {"wav_pcm24", rb::file(Form::Riff, {rb::fmt_pcm(2, 48000, 24), rb::data(pcm(20, 2, 24))})},
            {"wav_float", rb::file(Form::Riff, {rb::fmt_pcm(2, 44100, 32, 3), rb::fact(10), rb::data(pcm(10, 2, 32))})},
            {"wav_extensible", rb::file(Form::Riff, {rb::fmt_extensible(6, 48000, 24, 24, 0x3F, rb::ks_subformat(1)), rb::data(pcm(8, 6, 24))})},
            {"wav_ima_adpcm", rb::file(Form::Riff, {rb::fmt_ex(0x11, 1, 8000, 4055, 256, 4, rb::Bytes(2, std::byte{0x01})), rb::fact(500), rb::data(pcm(64, 1, 8))})},
            {"wav_mpeg1", rb::file(Form::Riff, {rb::fmt_mpeg1(2, 44100, 16000, 2), rb::fact(1152), rb::data(mb::cbr(4, cd))})},
            {"wav_mpeg3", rb::file(Form::Riff, {rb::fmt_mpeg3(2, 44100, 16000), rb::fact(1152), rb::data(mb::cbr(4, cd))})},
            {"wav_rifx", rb::file(Form::Rifx, {rb::fmt_pcm(2, 44100, 16, 1, true), rb::data(pcm(20, 2, 16, true))})},
            {"wav_rf64", rb::file(Form::Rf64, {rb::ds64(0, 160, 40, {{"junk", 5}}), rb::fmt_pcm(2, 44100, 16), rb::data(pcm(40, 2, 16))})},
            {"wav_bw64", rb::file(Form::Bw64, {rb::ds64(0, 160, 0), rb::fmt_pcm(2, 44100, 16), rb::data(pcm(40, 2, 16))})},
            {"wav_info", rb::file(Form::Riff, {rb::fmt_pcm(2, 44100, 16), info_list, rb::cset(1252), rb::data(pcm(10, 2, 16))})},
            {"wav_bext_cart_disp", rb::file(Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::bext(bs), rb::cart(cs), rb::disp(1, rb::Bytes{std::byte{'h'}, std::byte{'i'}, std::byte{0}}),
                                                          rb::data(pcm(10, 2, 16))})},
            {"wav_id3_chunk", rb::file(Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::data(pcm(10, 2, 16)), rb::id3(id3tag)})},
            {"wav_wavl", rb::file(Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::list("wavl", {rb::slnt(10), rb::data(pcm(10, 2, 16))})})},
            {"wav_leading_tag", mb::cat({id3tag, riff_pcm, mb::zeros(7)})},
            {"wav_wrong_sizes", rb::file(Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::data(pcm(10, 2, 16))}, 1000)},
        };
        const std::vector<std::pair<std::string, Bytes>> aiffs = {
            {"aiff_plain", rb::file(Form::Aiff, {rb::comm(2, 40, 16, 44100), rb::ssnd(pcm(40, 2, 16, true, true))})},
            {"aiff_text", rb::file(Form::Aiff, {rb::comm(1, 40, 8, 8000), rb::text("NAME", "Name"), rb::text("AUTH", "Author"), rb::text("(c) ", "Copy"),
                                                rb::text("ANNO", "Note"), rb::comt({{1, 2, "comment"}, {3, 4, "odd"}}), rb::ssnd(pcm(40, 1, 8, true, true), 4)})},
            {"aiff_id3", rb::file(Form::Aiff, {rb::comm(2, 10, 16, 48000), rb::ssnd(pcm(10, 2, 16, true, true)), rb::id3(id3tag, true)})},
            {"aifc_none", rb::file(Form::Aifc, {rb::fver(), rb::comm_c(2, 10, 16, 44100, "NONE", "not compressed"), rb::ssnd(pcm(10, 2, 16, true, true))})},
            {"aifc_sowt", rb::file(Form::Aifc, {rb::fver(), rb::comm_c(2, 10, 16, 44100, "sowt", "little"), rb::ssnd(pcm(10, 2, 16))})},
            {"aifc_ulaw", rb::file(Form::Aifc, {rb::fver(), rb::comm_c(1, 20, 16, 8000, "ulaw", ""), rb::ssnd(pcm(20, 1, 8))})},
            {"aiff_leading_tag", mb::cat({id3tag, rb::file(Form::Aiff, {rb::comm(1, 4, 16, 22050), rb::ssnd(pcm(4, 1, 16, true, true))}), mb::zeros(5)})},
        };
        for (const auto& [name, data] : wavs) {
            seed("fuzz_wav", name, data);
            seed("fuzz_open", name, data);
        }
        for (const auto& [name, data] : aiffs) {
            seed("fuzz_aiff", name, data);
            seed("fuzz_open", name, data);
        }
        // the codecs: the selector byte (see fuzz_riff_tags), then the payload
        const auto with_selector = [](uint8_t sel, const Bytes& payload) {
            Bytes b{static_cast<std::byte>(sel)};
            b.insert(b.end(), payload.begin(), payload.end());
            return b;
        };
        seed("fuzz_riff_tags", "bext", with_selector(0, rb::bext(bs).payload));
        seed("fuzz_riff_tags", "cart", with_selector(1, rb::cart(cs).payload));
        seed("fuzz_riff_tags", "disp_text", with_selector(2, rb::disp(1, rb::Bytes{std::byte{'h'}, std::byte{'i'}, std::byte{0}}).payload));
        seed("fuzz_riff_tags", "disp_dib", with_selector(2, rb::disp(8, rb::Bytes(20, std::byte{0x42})).payload));
        {
            Bytes p{std::byte{0xE4}, std::byte{0x04}};   // code page 1252
            for (const rb::Chunk& c : {rb::zstr("INAM", "Title"), rb::zstr("IART", std::string("Art\xE9st"))}) mb::append(p, rb::detail::chunk_bytes(c, false));
            seed("fuzz_riff_tags", "info_1252", with_selector(3, p));
            seed("fuzz_riff_tags", "info_big", with_selector(0x13, p));
            Bytes q{std::byte{0x03}, std::byte{0x00}};   // code page 3
            mb::append(q, rb::detail::chunk_bytes(rb::zstr("INAM", "x"), false));
            seed("fuzz_riff_tags", "info_unknown_page", with_selector(3, q));
        }
        {
            Bytes p;
            for (const rb::Chunk& c : {rb::text("NAME", "Name"), rb::text("ANNO", "Note"), rb::comt({{1, 2, "comment"}, {3, 4, "odd"}})})
                mb::append(p, rb::detail::chunk_bytes(c, true));
            seed("fuzz_riff_tags", "aiff_text", with_selector(4, p));
        }
        seed("fuzz_riff_tags", "fmt_pcm", with_selector(5, rb::fmt_pcm(2, 44100, 16).payload));
        seed("fuzz_riff_tags", "fmt_extensible", with_selector(5, rb::fmt_extensible(6, 48000, 24, 24, 0x3F, rb::ks_subformat(1)).payload));
        seed("fuzz_riff_tags", "fmt_extensible_be", with_selector(0x15, rb::fmt_extensible(2, 48000, 16, 16, 3, rb::ks_subformat(3)).payload));
        seed("fuzz_riff_tags", "fmt_mpeg1", with_selector(5, rb::fmt_mpeg1(2, 44100, 16000, 2).payload));
        {
            const auto r = rb::ext80(44100);
            Bytes e;
            for (const uint8_t v : r) e.push_back(static_cast<std::byte>(v));
            seed("fuzz_riff_tags", "ext80", with_selector(6, e));
        }
        seed("fuzz_riff_tags", "walk", with_selector(7, rb::detail::chunk_bytes(rb::fmt_pcm(2, 44100, 16), false)));
    }
    // FLAC streams of the builder (tests/support/flac_builder.hpp): every kind of frame and every block type the reader tests make
    {
        using fb::FrameSpec;
        using Spec = fb::StreamSpec;
        const auto base = [](FrameSpec::Kind kind) {
            Spec s;
            s.kind = kind;
            s.total_samples = 600;
            s.block_size = 200;
            return s;
        };
        std::vector<std::pair<std::string, Spec>> specs;
        specs.push_back({"constant", base(FrameSpec::Constant)});
        specs.push_back({"verbatim", base(FrameSpec::Verbatim)});
        {
            Spec s = base(FrameSpec::Fixed);
            s.order = 2;
            s.partition_order = 2;
            specs.push_back({"fixed2", s});
            s.order = 4;
            s.partition_order = 3;
            s.rice = {fb::kRiceEscape, 3};
            specs.push_back({"fixed4_escape", s});
            s.order = 0;
            s.rice5 = true;
            s.rice = {};
            specs.push_back({"fixed0_rice5", s});
        }
        {
            Spec s = base(FrameSpec::Lpc);
            s.order = 2;
            s.lpc_coefficients = {2, -1};
            s.lpc_shift = 0;
            s.partition_order = 1;
            specs.push_back({"lpc2", s});
            s.order = 8;
            s.lpc_coefficients = {3, -2, 1, 0, -1, 2, -3, 1};
            s.lpc_precision = 6;
            s.lpc_shift = 3;
            s.partition_order = 2;
            s.rice = {fb::kRiceEscape, 2, 5};
            s.rice5 = true;
            specs.push_back({"lpc8_escape_rice5", s});
        }
        {
            Spec s = base(FrameSpec::Verbatim);
            s.variable = true;
            s.block_sizes = {100, 300, 50, 4097};
            specs.push_back({"variable", s});
            s = base(FrameSpec::Verbatim);
            s.stereo_code = 8;
            specs.push_back({"left_side", s});
            s.stereo_code = 9;
            specs.push_back({"side_right", s});
            s.stereo_code = 10;
            specs.push_back({"mid_side", s});
            s = base(FrameSpec::Verbatim);
            s.channels = 6;
            s.bits = 24;
            s.rate = 96000;
            specs.push_back({"six_channels_24", s});
            s = base(FrameSpec::Verbatim);
            s.channels = 1;
            s.bits = 8;
            s.rate = 12345;
            s.block_size = 77;
            specs.push_back({"mono_8_uncommon", s});
            s = base(FrameSpec::Verbatim);
            s.channels = 1;
            s.bits = 20;
            s.wasted = {3};
            specs.push_back({"wasted_bits", s});
            s = base(FrameSpec::Verbatim);
            s.bits = 32;
            specs.push_back({"bits32", s});
            s = base(FrameSpec::Verbatim);
            s.streaminfo_total = false;
            s.set_md5 = false;
            specs.push_back({"unknown_total", s});
            s = base(FrameSpec::Verbatim);
            s.bits_code = 0;   // the bit depth from STREAMINFO
            s.rate_code = 0;
            specs.push_back({"codes_from_streaminfo", s});
        }
        const Bytes vorbis_fields = fb::vorbis_comment("AG4 test", {"TITLE=Title", "ARTIST=Artist", "ARTIST=Second", "WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0x3",
                                                                    "REPLAYGAIN_TRACK_GAIN=-6.5 dB", "NOEQUALS", "=empty", "UTF=\xC3\xA9\xFF", "METADATA_BLOCK_PICTURE=AAAA"}).payload;
        const Bytes png = {std::byte{0x89}, std::byte{'P'}, std::byte{'N'}, std::byte{'G'}, std::byte{0x0D}, std::byte{0x0A}, std::byte{0x1A}, std::byte{0x0A}};
        const fb::Block pic = fb::picture(3, "image/png", "front", 10, 10, 24, 0, png);
        const fb::Block linked = fb::picture(3, "-->", "link", 0, 0, 0, 0, Bytes{std::byte{'h'}, std::byte{'t'}, std::byte{'t'}, std::byte{'p'}});
        const std::vector<fb::Block> everything = {
            fb::padding(20),
            fb::application("ag4t", Bytes(10, std::byte{7})),
            fb::seektable({{0, 0, 200}, {200, 400, 200}, fb::placeholder_seek_point()}),
            fb::block(4, vorbis_fields),
            fb::cuesheet("1234567890123", 88200, true, {{0, 1, "USABC1234567", false, false, {{0, 1}, {100, 2}}}, {600, 170, "", false, false, {}}}),
            pic,
            linked,
            fb::block(99, Bytes(5, std::byte{1})),
        };
        for (const auto& [name, s] : specs) {
            const fb::Audio a = fb::audio(s);
            seed("fuzz_flac", name, fb::stream_of(a));
            seed("fuzz_open", "flac_" + name, fb::stream_of(a));
            // the frame: the values of STREAMINFO (see fuzz_flac_frame), then the first frame
            Bytes f;
            le32(f, a.info.rate);
            f.push_back(static_cast<std::byte>(a.info.bits));
            f.push_back(static_cast<std::byte>(a.info.channels));
            f.push_back(static_cast<std::byte>(a.info.min_block & 0xFF));
            f.push_back(static_cast<std::byte>(a.info.min_block >> 8));
            f.push_back(static_cast<std::byte>(a.info.max_block & 0xFF));
            f.push_back(static_cast<std::byte>(a.info.max_block >> 8));
            const size_t first_end = a.frame_offsets.size() > 1 ? a.frame_offsets[1] : a.frames.size();
            f.insert(f.end(), a.frames.begin(), a.frames.begin() + static_cast<std::ptrdiff_t>(first_end));
            seed("fuzz_flac_frame", name, f);
        }
        {
            Spec s = base(FrameSpec::Fixed);
            s.order = 1;
            const fb::Audio a = fb::audio(s);
            seed("fuzz_flac", "all_blocks", fb::stream_of(a, everything));
            seed("fuzz_open", "flac_all_blocks", fb::stream_of(a, everything));
            seed("fuzz_flac", "garbage_tail", mb::cat({fb::stream_of(a), mb::zeros(40)}));
            seed("fuzz_open", "flac_garbage_tail", mb::cat({fb::stream_of(a), mb::zeros(40)}));
            seed("fuzz_open", "flac_leading_tag",
                 mb::cat({ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'T'}), 0, 3), 0), fb::stream_of(a, {fb::block(4, vorbis_fields)})}));
            seed("fuzz_flac", "leading_tag",
                 mb::cat({ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'T'}), 0, 3), 0), fb::stream_of(a, {fb::block(4, vorbis_fields)})}));
            // deviation 1 (2026-10-11): APE, Lyrics3 and ID3v1 behind the last frame, with and without bytes in between
            const Bytes trailing = mb::cat({ape({{"Title", "t"}}, true, 2000), lyrics3v2("IND00002" "00ETT00005Title"), mb::id3v1()});
            seed("fuzz_flac", "trailing_tags", mb::cat({fb::stream_of(a), trailing}));
            seed("fuzz_open", "flac_trailing_tags", mb::cat({fb::stream_of(a), trailing}));
            seed("fuzz_flac", "junk_then_trailing_tags", mb::cat({fb::stream_of(a), mb::junk(50), mb::id3v1()}));
        }
        // deviation 9 (2026-10-11): frames that change channels, sample rate and bit depth against STREAMINFO (total samples 0)
        {
            Bytes frames;
            uint64_t number = 0;
            for (const auto& [code, rate, bits] : {std::tuple{0u, 44100u, 16u}, std::tuple{1u, 44100u, 16u}, std::tuple{10u, 48000u, 24u},
                                                   std::tuple{4u, 8000u, 8u}}) {
                FrameSpec f;
                f.number = number++;
                f.rate = rate;
                f.channels_code = code;
                f.bits = bits;
                f.samples = fb::pcm_samples(fb::frame_channels(code), 32, bits);
                mb::append(frames, fb::frame(f));
            }
            fb::StreamInfo si;
            si.min_block = si.max_block = 32;
            si.rate = 44100;
            si.channels = 5;
            si.bits = 16;
            si.total_samples = 0;
            seed("fuzz_flac", "changing_properties", fb::stream({fb::streaminfo_block(si)}, frames));
            seed("fuzz_open", "flac_changing_properties", fb::stream({fb::streaminfo_block(si)}, frames));
        }
        // deviation 4 (2026-10-11): pictures as base64 Vorbis fields; deviation 2a: values that are not UTF-8
        const Bytes picture_fields =
            fb::vorbis_comment("AG4 test \xA9", {"METADATA_BLOCK_PICTURE=" + fb::base64(pic.payload), "metadata_block_picture=" + fb::base64(linked.payload),
                                                 "COVERART=" + fb::base64(png), "COVERARTMIME=image/png", "COVERART=not base64", "DESCRIPTION=\xA9 Musi"})
                .payload;
        seed("fuzz_vorbis_comment", "pictures", picture_fields);
        {
            const fb::Audio a = fb::audio(base(FrameSpec::Constant));
            seed("fuzz_flac", "base64_pictures", fb::stream_of(a, {fb::block(4, picture_fields), pic}));
            seed("fuzz_open", "flac_base64_pictures", fb::stream_of(a, {fb::block(4, picture_fields), pic}));
        }
        seed("fuzz_vorbis_comment", "fields", vorbis_fields);
        seed("fuzz_vorbis_comment", "mask_upper", fb::vorbis_comment("v", {"waveformatextensible_channel_mask=0X0000003F"}).payload);
        seed("fuzz_vorbis_comment", "count_too_big", fb::vorbis_comment("v", {"A=b"}, 1000).payload);
        seed("fuzz_vorbis_comment", "empty", fb::vorbis_comment("", {}).payload);
        seed("fuzz_flac_picture", "png", pic.payload);
        seed("fuzz_flac_picture", "linked", linked.payload);
        seed("fuzz_flac_picture", "empty_fields", fb::picture(0, "", "", 0, 0, 0, 0, {}).payload);
        seed("fuzz_flac_picture", "reserved_type", fb::picture(99, "image/jpeg", "d\xC3\xA9", 1, 1, 8, 256, png).payload);
    }
    mp4_seeds();
    asf_seeds();
    ape_audio_seeds();
    wavpack_seeds();
    for (const auto& v : testsupport::ttab::vectors()) seed("fuzz_open", "tta_" + v.name, v.file);   // step 11
    for (const auto& v : testsupport::mpcb::vectors()) seed("fuzz_open", "musepack_" + v.name, v.file);   // step 12
    ogg_seeds();
    aac_seeds();
    write_seeds();
    seed("fuzz_ape", "v2_header", ape({{"Title", "t"}, {"Artist", "a"}, {"Cover Art (Front)", std::string("c.jpg\0\xFF\xD8", 7)}}, true, 2000));
    seed("fuzz_ape", "v1", ape({{"Title", "t"}}, false, 1000));
    seed("fuzz_ape", "binary", ape({{"Data", "\x01\x02"}}, false, 2000, 2));
    seed("fuzz_id3v1_lyrics3", "id3v1", mb::id3v1());
    seed("fuzz_id3v1_lyrics3", "lyrics3v2", lyrics3v2("IND00002" "00ETT00005Title"));
    seed("fuzz_id3v1_lyrics3", "lyrics3v1", mb::cat({mb::text("LYRICSBEGIN"), mb::text("some lyrics"), mb::text("LYRICSEND")}));
    seed("fuzz_inflate", "zeros", ib::zlib_of_zeros(Bytes{}, 3));
    seed("fuzz_inflate", "unsync", ib::b({0xFF, 0x00, 0xE0, 0xFF, 0x00, 0x00}));
    for (const auto& [name, data] : std::vector<std::pair<std::string, Bytes>>{
             {"latin1", ib::b({0, 'a', 0xE9, 0})}, {"utf16", ib::b({2, 0xFF, 0xFE, 'a', 0, 0, 0, 'b', 0})},
             {"utf16be", ib::b({3, 0, 'a', 0, 0, 0, 'b'})}, {"utf8", ib::b({4, 0xEF, 0xBB, 0xBF, 0xC3, 0xA9, 0, 'x'})}})
        seed("fuzz_text", name, data);
    for (const auto& entry : fs::directory_iterator(argv[2])) {
        if (entry.path().extension() == ".inc") continue;
        std::ifstream in(entry.path(), std::ios::binary);
        std::vector<char> c((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        Bytes data(c.size());
        for (size_t i = 0; i < c.size(); ++i) data[i] = static_cast<std::byte>(c[i]);
        seed("fuzz_image_info", entry.path().filename().string(), data);
    }
    std::printf("%d seeds written to %s\n", g_written, argv[1]);
    return 0;
}
