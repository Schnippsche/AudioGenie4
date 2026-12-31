// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/mp4_codec.hpp"

#include "formats/bit_reader.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <utility>

namespace ag4 {
namespace {

constexpr uint32_t kMp4a = mp4_type("mp4a");
constexpr uint32_t kEnca = mp4_type("enca");
constexpr uint32_t kAlac = mp4_type("alac");
constexpr uint32_t kFlac = mp4_type("fLaC");
constexpr uint32_t kOpus = mp4_type("Opus");
constexpr uint32_t kAc3 = mp4_type("ac-3");
constexpr uint32_t kEc3 = mp4_type("ec-3");
constexpr uint32_t kMp3Qt = mp4_type(".mp3");
constexpr uint32_t kMs55 = 0x6D730055;
constexpr uint32_t kChan = mp4_type("chan");

constexpr size_t kEsdsCap = 65536;     // the largest esds read; descriptors are small, a DecoderSpecificInfo of a few hundred bytes at most
constexpr size_t kHeadCap = 64;        // dac3, dec3 (a few bytes), dOps (11 + 2 + 255 = 268 at most), alac (52)
constexpr size_t kOpusCap = 11 + 2 + 255;

unsigned u8(std::byte b) noexcept { return static_cast<unsigned>(b); }
uint32_t be16(const std::byte* p) noexcept { return (u8(p[0]) << 8) | u8(p[1]); }
uint32_t be32(const std::byte* p) noexcept { return (u8(p[0]) << 24) | (u8(p[1]) << 16) | (u8(p[2]) << 8) | u8(p[3]); }

void add_issue(Mp4Issues& issues, Severity severity, uint64_t position, const std::string& path, std::string text) {
    issues.push_back(Mp4Issue{severity, position, path, std::move(text)});
}

std::string hex(uint64_t v, int digits = 2) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "0x%0*llX", digits, static_cast<unsigned long long>(v));
    return buf;
}

std::vector<std::byte> read_range(const ByteSource& src, const ByteRange& r, size_t cap) {
    return read_chunk(src, r.offset, static_cast<size_t>(std::min<uint64_t>(r.length, cap))).data;
}

// (the BitReader and the program_config_element parser are shared with the AAC reader: formats/bit_reader.hpp, formats/aac.hpp)

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------------------------
// esds
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

constexpr uint8_t kTagEsDescr = 0x03;
constexpr uint8_t kTagDecoderConfig = 0x04;
constexpr uint8_t kTagDecoderSpecific = 0x05;

struct Descr {
    uint8_t tag = 0;
    size_t body = 0;    // offset of the body
    size_t end = 0;     // offset behind the body, clamped to the limit
};

// Reads the tag and the expandable length (1 to 4 bytes of 7 bits, MSB = another byte follows) at `at`.  A length that runs past `limit` is clamped and
// reported.  nullopt (reported) if the header does not fit or the length has a fifth byte.
std::optional<Descr> read_descr(std::span<const std::byte> d, size_t at, size_t limit, uint64_t position, const std::string& path, Mp4Issues& issues) {
    if (at >= limit || limit - at < 2) {
        add_issue(issues, Severity::Warning, position + at, path, "'esds': a descriptor header does not fit");
        return std::nullopt;
    }
    Descr r;
    r.tag = static_cast<uint8_t>(u8(d[at]));
    size_t p = at + 1;
    uint64_t len = 0;
    for (int i = 0;; ++i) {
        if (p >= limit) {
            add_issue(issues, Severity::Warning, position + at, path, "'esds': the length of descriptor " + hex(r.tag) + " is cut off");
            return std::nullopt;
        }
        const unsigned b = u8(d[p++]);
        len = (len << 7) | (b & 0x7Fu);
        if ((b & 0x80u) == 0) break;
        if (i == 3) {
            add_issue(issues, Severity::Warning, position + at, path, "'esds': the length of descriptor " + hex(r.tag) + " has more than 4 bytes");
            return std::nullopt;
        }
    }
    r.body = p;
    if (len > limit - p) {
        add_issue(issues, Severity::Warning, position + at, path,
                  "'esds': descriptor " + hex(r.tag) + " states " + std::to_string(len) + " bytes, " + std::to_string(limit - p) + " are left; clamped");
        r.end = limit;
    } else {
        r.end = p + static_cast<size_t>(len);
    }
    return r;
}

}  // namespace

std::optional<Mp4Esds> parse_esds(std::span<const std::byte> d, uint64_t position, const std::string& path, Mp4Issues& issues) {
    if (d.size() < 4) {
        add_issue(issues, Severity::Warning, position, path, "'esds' has " + std::to_string(d.size()) + " bytes, 4 are needed for version and flags; not read");
        return std::nullopt;
    }
    if (u8(d[0]) != 0) {
        add_issue(issues, Severity::Warning, position, path, "'esds' has version " + std::to_string(u8(d[0])) + ", only 0 is known; not read");
        return std::nullopt;
    }
    const std::optional<Descr> es = read_descr(d, 4, d.size(), position, path, issues);
    if (!es) return std::nullopt;
    if (es->tag != kTagEsDescr) {
        add_issue(issues, Severity::Warning, position + 4, path, "'esds': the first descriptor is " + hex(es->tag) + ", not the ES_Descriptor (0x03); not read");
        return std::nullopt;
    }
    Mp4Esds out;
    size_t at = es->body;
    const size_t end = es->end;
    if (end - at < 3) {
        add_issue(issues, Severity::Warning, position + at, path, "'esds': the ES_Descriptor has " + std::to_string(end - at) + " bytes, 3 are needed; not read");
        return std::nullopt;
    }
    out.es_id = static_cast<uint16_t>(be16(d.data() + at));
    const unsigned flags = u8(d[at + 2]);
    out.stream_priority = static_cast<uint8_t>(flags & 0x1F);
    at += 3;
    auto need = [&](size_t n, const char* what) {
        if (end - at >= n) return true;
        add_issue(issues, Severity::Warning, position + at, path, std::string("'esds': the ES_Descriptor is cut off in the ") + what);
        return false;
    };
    if (flags & 0x80) {
        if (!need(2, "dependsOn_ES_ID")) return out;
        out.depends_on_es_id = static_cast<uint16_t>(be16(d.data() + at));
        at += 2;
    }
    if (flags & 0x40) {
        if (!need(1, "URLlength")) return out;
        const size_t n = u8(d[at]);
        ++at;
        if (!need(n, "URLstring")) return out;
        out.url = std::string(reinterpret_cast<const char*>(d.data() + at), n);
        at += n;
    }
    if (flags & 0x20) {
        if (!need(2, "OCR_ES_Id")) return out;
        out.ocr_es_id = static_cast<uint16_t>(be16(d.data() + at));
        at += 2;
    }
    // the sub-descriptors of the ES_Descriptor: the first DecoderConfigDescriptor counts, the others (SLConfigDescriptor, ...) are skipped
    bool config_seen = false;
    while (end - at >= 2) {
        const std::optional<Descr> sub = read_descr(d, at, end, position, path, issues);
        if (!sub) break;
        at = sub->end;
        if (sub->tag != kTagDecoderConfig || config_seen) continue;
        config_seen = true;
        const size_t body = sub->body, dend = sub->end;
        if (dend - body < 13) {
            add_issue(issues, Severity::Warning, position + body, path,
                      "'esds': the DecoderConfigDescriptor has " + std::to_string(dend - body) + " bytes, 13 are needed; not read");
            continue;
        }
        out.has_decoder_config = true;
        out.object_type = static_cast<uint8_t>(u8(d[body]));
        const unsigned st = u8(d[body + 1]);
        out.stream_type = static_cast<uint8_t>(st >> 2);
        out.up_stream = (st & 2) != 0;
        out.buffer_size_db = (u8(d[body + 2]) << 16) | (u8(d[body + 3]) << 8) | u8(d[body + 4]);
        out.max_bitrate = be32(d.data() + body + 5);
        out.avg_bitrate = be32(d.data() + body + 9);
        size_t p = body + 13;
        bool dsi_seen = false;
        while (dend - p >= 2) {
            const std::optional<Descr> inner = read_descr(d, p, dend, position, path, issues);
            if (!inner) break;
            p = inner->end;
            if (inner->tag != kTagDecoderSpecific || dsi_seen) continue;
            dsi_seen = true;
            out.has_decoder_specific_info = true;
            out.decoder_specific_info.assign(d.begin() + static_cast<std::ptrdiff_t>(inner->body), d.begin() + static_cast<std::ptrdiff_t>(inner->end));
        }
        if (out.object_type == 0) add_issue(issues, Severity::Warning, position + body, path, "'esds': the objectTypeIndication 0x00 is forbidden");
        if (out.stream_type != 5) {
            add_issue(issues, Severity::Warning, position + body + 1, path, "'esds': the stream type is " + std::to_string(out.stream_type) + ", not audio (5)");
        }
    }
    if (!config_seen) add_issue(issues, Severity::Warning, position + es->body, path, "'esds': the ES_Descriptor has no DecoderConfigDescriptor");
    return out;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// AudioSpecificConfig
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

constexpr std::array<uint32_t, 13> kAscRates = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};

// 5 bits; 31 is the escape: 32 + 6 more bits.
uint32_t read_aot(BitReader& r) {
    const uint32_t aot = r.read(5);
    if (aot == 31) return 32 + r.read(6);
    return aot;
}

// The 4-bit index (and the 24 bits of the explicit rate); a reserved index leaves the rate 0 and is reported by the caller through `reserved`.
uint32_t read_rate(BitReader& r, uint32_t& index, bool& reserved) {
    index = r.read(4);
    reserved = false;
    if (index == 15) return r.read(24);
    if (index < kAscRates.size()) return kAscRates[index];
    reserved = true;
    return 0;
}

bool has_ga_specific_config(uint32_t aot) noexcept {
    switch (aot) {
        case 1: case 2: case 3: case 4: case 6: case 7: case 17: case 19: case 20: case 21: case 22: case 23: return true;
        default: return false;
    }
}
bool has_ep_config(uint32_t aot) noexcept {
    switch (aot) {   // the object types of the digest's list that have a GASpecificConfig (the others are not parsed that far)
        case 17: case 19: case 20: case 21: case 22: case 23: return true;
        default: return false;
    }
}

uint32_t channels_of_configuration(uint32_t cfg) noexcept {
    switch (cfg) {
        case 1: return 1;
        case 2: return 2;
        case 3: return 3;
        case 4: return 4;
        case 5: return 5;
        case 6: return 6;
        case 7: return 8;
        case 11: return 7;
        case 12: return 8;
        case 13: return 24;
        case 14: return 8;
        default: return 0;   // 0 = program_config_element, 8 to 10 and 15 reserved
    }
}

void finish_asc(Mp4AudioSpecificConfig& c) {
    c.output_sample_rate = c.sbr ? c.extension_sample_rate : c.core_sample_rate;
    c.output_channels = c.ps ? 2 : c.channels;
}

}  // namespace

std::optional<Mp4AudioSpecificConfig> parse_audio_specific_config(std::span<const std::byte> data, uint64_t position, const std::string& path, Mp4Issues& issues) {
    BitReader r(data);
    Mp4AudioSpecificConfig c;
    auto warn = [&](const std::string& text) { add_issue(issues, Severity::Warning, position, path, text); };
    auto info = [&](const std::string& text) { add_issue(issues, Severity::Info, position, path, text); };

    uint32_t aot = read_aot(r);
    bool reserved = false;
    c.core_sample_rate = read_rate(r, c.sampling_frequency_index, reserved);
    c.channel_configuration = r.read(4);
    if (r.failed()) {
        warn("AudioSpecificConfig: " + std::to_string(data.size()) + " bytes end before the channel configuration; not read");
        return std::nullopt;
    }
    c.outer_audio_object_type = aot;
    c.audio_object_type = aot;
    if (reserved) warn("AudioSpecificConfig: the sampling frequency index " + std::to_string(c.sampling_frequency_index) + " is reserved; the rate stays 0");
    if (c.sampling_frequency_index == 15 && c.core_sample_rate == 0) warn("AudioSpecificConfig: the explicit sampling frequency is 0");
    c.channels = channels_of_configuration(c.channel_configuration);
    if (c.channel_configuration != 0 && c.channels == 0) {
        warn("AudioSpecificConfig: the channel configuration " + std::to_string(c.channel_configuration) + " is reserved; the channels stay 0");
    }

    // explicit hierarchical signalling
    if (aot == 5 || aot == 29) {
        c.signalling = Mp4AscSignalling::Hierarchical;
        c.sbr = true;
        c.ps = aot == 29;
        c.extension_audio_object_type = 5;
        c.extension_sample_rate = read_rate(r, c.extension_sampling_frequency_index, reserved);
        if (reserved) warn("AudioSpecificConfig: the extension sampling frequency index " + std::to_string(c.extension_sampling_frequency_index) + " is reserved");
        aot = read_aot(r);
        if (aot == 22) c.extension_channel_configuration = r.read(4);
        if (r.failed()) {
            warn("AudioSpecificConfig: the bits end inside the SBR / PS signalling");
            c.complete = false;
            finish_asc(c);
            return c;
        }
        c.audio_object_type = aot;
    }

    bool parsed = false;   // the specific config was read to its end and the position is known
    if (has_ga_specific_config(aot)) {
        c.frame_length_flag = r.read(1) != 0;
        c.depends_on_core_coder = r.read(1) != 0;
        if (c.depends_on_core_coder) c.core_coder_delay = r.read(14);
        c.extension_flag = r.read(1) != 0;
        if (c.channel_configuration == 0 && !r.failed()) {
            Mp4ProgramConfig pce;
            const bool ok = read_aac_program_config(r, pce);   // byte_alignment() is relative to the start of the AudioSpecificConfig
            if (ok) {
                c.channels = pce.channels;
                if (pce.channels == 0) warn("AudioSpecificConfig: the program_config_element describes no channels");
                c.pce = std::move(pce);
            } else {
                c.pce = std::move(pce);   // the elements read so far; channels stay 0
            }
        }
        if (aot == 6 || aot == 20) c.layer_nr = r.read(3);
        if (c.extension_flag) {
            if (aot == 22) {
                r.read(5);    // numOfSubFrame
                r.read(11);   // layer_length
            }
            if (aot == 17 || aot == 19 || aot == 20 || aot == 23) r.read(3);   // aacSectionDataResilienceFlag, aacScalefactorDataResilienceFlag, aacSpectralDataResilienceFlag
            if (r.read(1) != 0 && !r.failed()) warn("AudioSpecificConfig: extensionFlag3 is set (it must be 0)");
        }
        c.frame_length = aot == 23 ? (c.frame_length_flag ? 480 : 512) : (c.frame_length_flag ? 960 : 1024);
        if (has_ep_config(aot)) {
            c.ep_config = r.read(2);
        }
        if (r.failed()) {
            warn("AudioSpecificConfig: the bits end inside the GASpecificConfig");
            c.complete = false;
            c.frame_length = 0;
            finish_asc(c);
            return c;
        }
        if (has_ep_config(aot) && c.ep_config >= 2) {
            warn("AudioSpecificConfig: epConfig " + std::to_string(c.ep_config) + " is not supported; the rest of the configuration is not read");
        } else {
            parsed = true;
        }
        c.specific_config_parsed = true;
    } else if (c.channel_configuration == 0) {
        info("AudioSpecificConfig: channel configuration 0 needs the program_config_element, which the specific config of audio object type " + std::to_string(aot) +
             " is not read for; the channels stay 0");
    }

    // backward compatible implicit signalling: only behind a configuration that was read to its end
    if (parsed && c.signalling == Mp4AscSignalling::None && r.left() >= 16) {
        if (r.read(11) == 0x2B7) {
            const uint32_t ext = read_aot(r);
            if (ext == 5 || ext == 22) {
                c.extension_audio_object_type = ext;
                c.signalling = Mp4AscSignalling::Backward;
                c.sbr = r.read(1) != 0;
                if (c.sbr) {
                    c.extension_sample_rate = read_rate(r, c.extension_sampling_frequency_index, reserved);
                    if (reserved && !r.failed()) warn("AudioSpecificConfig: the extension sampling frequency index " + std::to_string(c.extension_sampling_frequency_index) + " is reserved");
                    if (ext == 22) c.extension_channel_configuration = r.read(4);
                    if (ext == 5 && !r.failed() && r.left() >= 12 && r.read(11) == 0x548) c.ps = r.read(1) != 0;
                }
                if (r.failed()) {
                    warn("AudioSpecificConfig: the bits end inside the backward compatible SBR signalling");
                    c.complete = false;
                }
            }
            // another extension object type: nothing is read of it
        }
    }
    finish_asc(c);
    return c;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// AC-3, E-AC-3
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

constexpr std::array<uint32_t, 3> kAc3Rates = {48000, 44100, 32000};
constexpr std::array<uint8_t, 8> kAcmodChannels = {2, 1, 2, 3, 3, 4, 4, 5};   // ETSI TS 102 366 Table 4.3: 1+1, 1/0, 2/0, 3/0, 2/1, 3/1, 2/2, 3/2
constexpr std::array<uint16_t, 19> kAc3BitRates = {32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 448, 512, 576, 640};   // kbit/s, Table 4.13

// The channels a dependent substream adds, by chan_loc bit (ETSI TS 102 366 F.6.2): Lc/Rc 2, Lrs/Rrs 2, Cs 1, Ts 1, Lsd/Rsd 2, Lw/Rw 2, Lvh/Rvh 2, Cvh 1, LFE2 1.
uint32_t chan_loc_channels(uint32_t chan_loc) noexcept {
    constexpr std::array<uint8_t, 9> weight = {2, 2, 1, 1, 2, 2, 2, 1, 1};
    uint32_t n = 0;
    for (unsigned i = 0; i < weight.size(); ++i)
        if (chan_loc & (1u << i)) n += weight[i];
    return n;
}

}  // namespace

std::optional<Mp4Ac3> parse_dac3(std::span<const std::byte> d, uint64_t position, const std::string& path, Mp4Issues& issues) {
    if (d.size() < 3) {
        add_issue(issues, Severity::Warning, position, path, "'dac3' has " + std::to_string(d.size()) + " bytes, 3 are needed; not read");
        return std::nullopt;
    }
    BitReader r(d);
    Mp4Ac3 a;
    a.fscod = static_cast<uint8_t>(r.read(2));
    a.bsid = static_cast<uint8_t>(r.read(5));
    a.bsmod = static_cast<uint8_t>(r.read(3));
    a.acmod = static_cast<uint8_t>(r.read(3));
    a.lfeon = r.read(1) != 0;
    a.bit_rate_code = static_cast<uint8_t>(r.read(5));
    if (a.fscod < kAc3Rates.size()) {
        a.sample_rate = kAc3Rates[a.fscod];
    } else {
        add_issue(issues, Severity::Warning, position, path, "'dac3': fscod 3 is reserved; the sample rate stays 0");
    }
    a.channels = kAcmodChannels[a.acmod] + (a.lfeon ? 1u : 0u);
    if (a.bit_rate_code < kAc3BitRates.size()) {
        a.bit_rate = kAc3BitRates[a.bit_rate_code] * 1000u;
    } else {
        add_issue(issues, Severity::Warning, position, path, "'dac3': bit_rate_code " + std::to_string(a.bit_rate_code) + " is above 18; the bit rate stays 0");
    }
    return a;
}

std::optional<Mp4Eac3> parse_dec3(std::span<const std::byte> d, uint64_t position, const std::string& path, Mp4Issues& issues) {
    if (d.size() < 2) {
        add_issue(issues, Severity::Warning, position, path, "'dec3' has " + std::to_string(d.size()) + " bytes, 2 are needed; not read");
        return std::nullopt;
    }
    BitReader r(d);
    Mp4Eac3 e;
    e.data_rate = r.read(13);
    e.declared_substreams = r.read(3) + 1;
    for (uint32_t i = 0; i < e.declared_substreams; ++i) {
        if (r.left() < 24) break;
        Mp4Eac3Substream s;
        s.fscod = static_cast<uint8_t>(r.read(2));
        s.bsid = static_cast<uint8_t>(r.read(5));
        r.read(1);   // reserved
        s.asvc = r.read(1) != 0;
        s.bsmod = static_cast<uint8_t>(r.read(3));
        s.acmod = static_cast<uint8_t>(r.read(3));
        s.lfeon = r.read(1) != 0;
        r.read(3);   // reserved
        s.num_dep_sub = static_cast<uint8_t>(r.read(4));
        if (s.num_dep_sub > 0) {
            if (r.left() < 9) break;
            s.chan_loc = static_cast<uint16_t>(r.read(9));
        } else {
            r.read(1);   // reserved
        }
        s.channels = kAcmodChannels[s.acmod] + (s.lfeon ? 1u : 0u) + chan_loc_channels(s.chan_loc);
        e.substreams.push_back(s);
    }
    if (e.substreams.size() != e.declared_substreams) {
        add_issue(issues, Severity::Warning, position, path,
                  "'dec3' declares " + std::to_string(e.declared_substreams) + " independent substreams, " + std::to_string(e.substreams.size()) + " fit the box");
    }
    e.bit_rate = e.data_rate * 1000u;
    if (!e.substreams.empty()) {
        const Mp4Eac3Substream& s = e.substreams.front();
        e.channels = s.channels;
        if (s.fscod < kAc3Rates.size()) {
            e.sample_rate = kAc3Rates[s.fscod];
        } else {
            add_issue(issues, Severity::Info, position, path, "'dec3': fscod 3 stands for a reduced sample rate that is in the bitstream; the sample rate stays 0");
        }
    }
    return e;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Opus
// ---------------------------------------------------------------------------------------------------------------------------------------

std::optional<Mp4Opus> parse_dops(std::span<const std::byte> d, uint64_t position, const std::string& path, Mp4Issues& issues) {
    if (d.empty()) {
        add_issue(issues, Severity::Warning, position, path, "'dOps' is empty; not read");
        return std::nullopt;
    }
    if (u8(d[0]) != 0) {
        add_issue(issues, Severity::Warning, position, path, "'dOps' has version " + std::to_string(u8(d[0])) + ", only 0 is known; not read");
        return std::nullopt;
    }
    if (d.size() < 11) {
        add_issue(issues, Severity::Warning, position, path, "'dOps' has " + std::to_string(d.size()) + " bytes, 11 are needed; not read");
        return std::nullopt;
    }
    Mp4Opus o;
    o.version = 0;
    o.output_channel_count = static_cast<uint8_t>(u8(d[1]));
    o.pre_skip = static_cast<uint16_t>(be16(d.data() + 2));
    o.input_sample_rate = be32(d.data() + 4);
    o.output_gain = static_cast<int16_t>(be16(d.data() + 8));
    o.channel_mapping_family = static_cast<uint8_t>(u8(d[10]));
    if (o.output_channel_count == 0) add_issue(issues, Severity::Warning, position, path, "'dOps': OutputChannelCount is 0");
    if (o.channel_mapping_family != 0) {
        const size_t need = 13 + static_cast<size_t>(o.output_channel_count);
        if (d.size() < 13) {
            add_issue(issues, Severity::Warning, position, path, "'dOps': the channel mapping table is cut off (family " + std::to_string(o.channel_mapping_family) + ")");
        } else {
            o.stream_count = static_cast<uint8_t>(u8(d[11]));
            o.coupled_count = static_cast<uint8_t>(u8(d[12]));
            const size_t have = std::min<size_t>(d.size() - 13, o.output_channel_count);
            for (size_t i = 0; i < have; ++i) o.channel_mapping.push_back(static_cast<uint8_t>(u8(d[13 + i])));
            if (d.size() < need) {
                add_issue(issues, Severity::Warning, position, path,
                          "'dOps': ChannelMapping has " + std::to_string(have) + " of " + std::to_string(o.output_channel_count) + " entries");
            }
        }
    } else if (o.output_channel_count > 2) {
        add_issue(issues, Severity::Warning, position, path, "'dOps': channel mapping family 0 allows 1 or 2 channels, OutputChannelCount is " + std::to_string(o.output_channel_count));
    }
    return o;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// FLAC
// ---------------------------------------------------------------------------------------------------------------------------------------

std::optional<Mp4FlacConfig> parse_dfla(std::span<const std::byte> d, uint64_t position, const std::string& path, Mp4Issues& issues) {
    if (d.size() < 4) {
        add_issue(issues, Severity::Warning, position, path, "'dfLa' has " + std::to_string(d.size()) + " bytes, 4 are needed for version and flags; not read");
        return std::nullopt;
    }
    if (u8(d[0]) != 0) {
        add_issue(issues, Severity::Warning, position, path, "'dfLa' has version " + std::to_string(u8(d[0])) + ", only 0 is known; not read");
        return std::nullopt;
    }
    if (d.size() < 8) {
        add_issue(issues, Severity::Warning, position, path, "'dfLa' has no metadata block header; not read");
        return std::nullopt;
    }
    const unsigned type = u8(d[4]) & 0x7F;
    const uint32_t length = (u8(d[5]) << 16) | (u8(d[6]) << 8) | u8(d[7]);
    if (type != 0) {
        add_issue(issues, Severity::Warning, position + 4, path, "'dfLa': the first metadata block is type " + std::to_string(type) + ", not STREAMINFO (0); not read");
        return std::nullopt;
    }
    if (length != 34) add_issue(issues, Severity::Warning, position + 4, path, "'dfLa': the STREAMINFO block has " + std::to_string(length) + " bytes, 34 are defined");
    const size_t avail = d.size() - 8;
    if (avail < length) add_issue(issues, Severity::Warning, position + 4, path, "'dfLa': the STREAMINFO block states " + std::to_string(length) + " bytes, " + std::to_string(avail) + " are left");
    if (avail < 34) {
        add_issue(issues, Severity::Warning, position + 8, path, "'dfLa': the STREAMINFO block is cut off (" + std::to_string(avail) + " bytes); not read");
        return std::nullopt;
    }
    std::vector<std::string> problems;
    const std::optional<FlacStreamInfo> si = parse_flac_streaminfo(d.subspan(8, 34), &problems);
    if (!si) return std::nullopt;
    for (const std::string& p : problems) add_issue(issues, Severity::Warning, position + 8, path, "'dfLa': " + p);
    Mp4FlacConfig c;
    c.stream_info = *si;
    c.total_samples = si->total_samples;
    return c;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// ALAC
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

// Apple's channel layout tags of the cookie description: (layout << 16) | channels.
constexpr std::array<uint32_t, 8> kAlacLayoutTags = {0x00640001, 0x00650002, 0x00710003, 0x00740004, 0x00780005, 0x007C0006, 0x008E0007, 0x007F0008};

}  // namespace

std::optional<Mp4AlacConfig> parse_alac(std::span<const std::byte> d, const std::optional<Mp4ChannelLayout>& chan_box, uint64_t position, const std::string& path,
                                        Mp4Issues& issues) {
    if (d.size() < 4) {
        add_issue(issues, Severity::Warning, position, path, "'alac' has " + std::to_string(d.size()) + " bytes, 4 are needed for version and flags; not read");
        return std::nullopt;
    }
    if (u8(d[0]) != 0) {
        add_issue(issues, Severity::Warning, position, path, "'alac' has version " + std::to_string(u8(d[0])) + ", only 0 is known; not read");
        return std::nullopt;
    }
    if (d.size() < 28) {
        add_issue(issues, Severity::Warning, position, path, "'alac' has " + std::to_string(d.size()) + " bytes, 28 are needed for the cookie; not read");
        return std::nullopt;
    }
    const std::byte* p = d.data() + 4;
    Mp4AlacConfig a;
    a.frame_length = be32(p);
    a.compatible_version = static_cast<uint8_t>(u8(p[4]));
    if (a.compatible_version != 0) {
        add_issue(issues, Severity::Warning, position + 8, path, "'alac': compatibleVersion is " + std::to_string(a.compatible_version) + ", only 0 is known; not read");
        return std::nullopt;
    }
    a.bit_depth = static_cast<uint8_t>(u8(p[5]));
    a.pb = static_cast<uint8_t>(u8(p[6]));
    a.mb = static_cast<uint8_t>(u8(p[7]));
    a.kb = static_cast<uint8_t>(u8(p[8]));
    a.channels = static_cast<uint8_t>(u8(p[9]));
    a.max_run = static_cast<uint16_t>(be16(p + 10));
    a.max_frame_bytes = be32(p + 12);
    a.avg_bit_rate = be32(p + 16);
    a.sample_rate = be32(p + 20);
    if (a.frame_length == 0) add_issue(issues, Severity::Warning, position + 4, path, "'alac': frameLength is 0");
    if (a.bit_depth > 32) add_issue(issues, Severity::Warning, position + 9, path, "'alac': bitDepth " + std::to_string(a.bit_depth) + " is above 32");
    if (a.channels == 0) add_issue(issues, Severity::Warning, position + 13, path, "'alac': numChannels is 0");
    if (a.sample_rate == 0) add_issue(issues, Severity::Warning, position + 24, path, "'alac': sampleRate is 0");

    // the optional ALACChannelLayoutInfo: size (24), 'chan', version and flags, the layout tag, two reserved words
    const size_t rest = d.size() - 28;
    if (rest >= 8 && be32(d.data() + 32) == kChan) {
        if (rest < 24) {
            add_issue(issues, Severity::Warning, position + 28, path, "'alac': the channel layout info has " + std::to_string(rest) + " bytes, 24 are needed; not read");
        } else {
            if (be32(d.data() + 28) != 24) add_issue(issues, Severity::Warning, position + 28, path, "'alac': the channel layout info states " + std::to_string(be32(d.data() + 28)) + " bytes, 24 are defined");
            a.layout_tag = be32(d.data() + 40);
            a.layout_source = Mp4AlacLayoutSource::InCookie;
        }
    } else if (rest > 0) {
        add_issue(issues, Severity::Info, position + 28, path, "'alac': " + std::to_string(rest) + " bytes behind the cookie are not a channel layout info; ignored");
    }
    if (a.layout_source == Mp4AlacLayoutSource::None && chan_box) {
        a.layout_tag = chan_box->layout_tag;
        a.layout_source = Mp4AlacLayoutSource::ChanBox;
    } else if (a.layout_source == Mp4AlacLayoutSource::InCookie && chan_box && chan_box->layout_tag != a.layout_tag) {
        add_issue(issues, Severity::Warning, position + 40, path,
                  "'alac': the channel layout of the cookie (" + hex(a.layout_tag, 8) + ") differs from the 'chan' box (" + hex(chan_box->layout_tag, 8) + "); the cookie wins");
    }
    if (a.layout_source != Mp4AlacLayoutSource::None) {
        const bool known = std::find(kAlacLayoutTags.begin(), kAlacLayoutTags.end(), a.layout_tag) != kAlacLayoutTags.end();
        if (!known) {
            add_issue(issues, Severity::Info, position + 28, path, "'alac': the channel layout tag " + hex(a.layout_tag, 8) + " is not one of the eight of the cookie description");
        } else if ((a.layout_tag & 0xFFFF) != a.channels) {
            add_issue(issues, Severity::Warning, position + 28, path,
                      "'alac': the channel layout tag " + hex(a.layout_tag, 8) + " is for " + std::to_string(a.layout_tag & 0xFFFF) + " channels, numChannels is " + std::to_string(a.channels));
        }
    }
    return a;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// MPEG audio
// ---------------------------------------------------------------------------------------------------------------------------------------

std::optional<Mp4MpegAudio> parse_mpeg_audio_sample(std::span<const std::byte> s, unsigned object_type, uint64_t position, const std::string& path, Mp4Issues& issues) {
    if (s.size() < 4) {
        add_issue(issues, Severity::Warning, position, path, "the first sample has " + std::to_string(s.size()) + " bytes, an MPEG audio frame header needs 4; not read");
        return std::nullopt;
    }
    const std::optional<mpeg::FrameHeader> h = mpeg::parse_frame_header(std::span<const std::byte, 4>(s.data(), 4));
    if (!h) {
        add_issue(issues, Severity::Warning, position, path, "the first sample does not start with a valid MPEG audio frame header; not read");
        return std::nullopt;
    }
    Mp4MpegAudio m;
    m.version = h->version;
    m.layer = h->layer;
    m.sample_rate = h->sample_rate;
    m.channels = h->mode == ChannelMode::Mono ? 1u : 2u;
    m.bit_rate = h->bitrate;
    m.samples_per_frame = h->samples;
    if (object_type == 0x6B && h->version != mpeg::Version::Mpeg1) {
        add_issue(issues, Severity::Info, position, path, "the objectTypeIndication 0x6B is MPEG-1 audio, the first frame is not MPEG-1");
    } else if (object_type == 0x69 && h->version == mpeg::Version::Mpeg1) {
        add_issue(issues, Severity::Info, position, path, "the objectTypeIndication 0x69 is MPEG-2 audio, the first frame is MPEG-1");
    }
    return m;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// The entry
// ---------------------------------------------------------------------------------------------------------------------------------------

Codec mp4_codec_for_format(uint32_t format, uint32_t lpcm_format_flags) noexcept {
    switch (format) {
        case kMp3Qt:
        case kMs55: return Codec::Mp3;
        case kAlac: return Codec::Alac;
        case kFlac: return Codec::Flac;
        case kOpus: return Codec::Opus;
        case kAc3: return Codec::Ac3;
        case kEc3: return Codec::Eac3;
        case mp4_type("lpcm"): return (lpcm_format_flags & 1) != 0 ? Codec::PcmFloat : Codec::Pcm;
        case mp4_type("twos"):
        case mp4_type("sowt"):
        case mp4_type("in24"):
        case mp4_type("in32"):
        case mp4_type("raw "):
        case mp4_type("NONE"): return Codec::Pcm;
        case mp4_type("fl32"):
        case mp4_type("fl64"): return Codec::PcmFloat;
        case mp4_type("ulaw"): return Codec::MuLaw;
        case mp4_type("alaw"): return Codec::ALaw;
        case mp4_type("ima4"): return Codec::Adpcm;
        default: return Codec::Other;
    }
}

namespace {

bool is_aac_family(uint32_t aot) noexcept {
    switch (aot) {
        case 1: case 2: case 3: case 4: case 5: case 6: case 17: case 19: case 20: case 22: case 23: case 29: case 39: return true;
        default: return false;
    }
}

Codec codec_of_audio_object_type(uint32_t aot) noexcept {
    switch (aot) {
        case 32: return Codec::Mp1;
        case 33: return Codec::Mp2;
        case 34: return Codec::Mp3;
        default: return is_aac_family(aot) ? Codec::Aac : Codec::Other;
    }
}

Codec codec_of_layer(mpeg::Layer l) noexcept {
    switch (l) {
        case mpeg::Layer::I: return Codec::Mp1;
        case mpeg::Layer::II: return Codec::Mp2;
        default: return Codec::Mp3;
    }
}

void take_asc(Mp4CodecInfo& info, const Mp4AudioSpecificConfig& a) {
    info.sample_rate = a.output_sample_rate;
    info.core_sample_rate = a.core_sample_rate;
    info.channels = a.output_channels;
}

void take_mpeg(Mp4CodecInfo& info, const Mp4MpegAudio& m) {
    info.mpeg = m;
    info.sample_rate = m.sample_rate;
    info.channels = m.channels;
}

}  // namespace

Mp4CodecInfo read_codec_config(const ByteSource& src, const Mp4SampleEntry& entry, const std::string& path, Mp4Issues& issues, const std::optional<ByteRange>& first_sample) {
    Mp4CodecInfo info;
    info.raw_codec_id = entry.format;
    info.format = entry.format;
    const uint64_t at = entry.range.offset;
    if (entry.format == kEnca) {
        info.encrypted = true;
        add_issue(issues, Severity::Warning, at, path, "the audio is encrypted ('enca'); the configuration is read as its original format");
        if (entry.sinf_format) {
            info.format = *entry.sinf_format;
        } else {
            add_issue(issues, Severity::Warning, at, path, "'enca' has no 'sinf/frma' naming the original format");
            return info;
        }
    }
    info.codec = mp4_codec_for_format(info.format, entry.format_flags);
    if (!entry.audio) return info;

    const uint32_t format = info.format;
    if (format == kMp4a) {
        info.codec = Codec::Other;
        if (!entry.esds) {
            add_issue(issues, Severity::Warning, at, path, "the 'mp4a' entry has no 'esds'");
            return info;
        }
        const std::string epath = path + "/esds";
        const std::vector<std::byte> bytes = read_range(src, *entry.esds, kEsdsCap);
        info.esds = parse_esds(bytes, entry.esds->offset, epath, issues);
        if (!info.esds || !info.esds->has_decoder_config) return info;
        const Mp4Esds& e = *info.esds;
        info.nominal_bit_rate = e.avg_bitrate;
        info.max_bit_rate = e.max_bitrate;
        const bool want_asc = e.object_type == 0x40 || (e.object_type >= 0x66 && e.object_type <= 0x68);
        if (want_asc && e.has_decoder_specific_info) {
            info.asc = parse_audio_specific_config(e.decoder_specific_info, entry.esds->offset, epath + "/AudioSpecificConfig", issues);
        }
        if (e.object_type == 0x40) {
            if (!e.has_decoder_specific_info) {
                add_issue(issues, Severity::Warning, entry.esds->offset, epath, "objectTypeIndication 0x40 without a DecoderSpecificInfo: the audio object type is unknown");
            } else if (info.asc) {
                info.codec = codec_of_audio_object_type(info.asc->audio_object_type);
                info.profile = info.asc->profile();
                take_asc(info, *info.asc);
            }
        } else if (e.object_type >= 0x66 && e.object_type <= 0x68) {
            info.codec = Codec::Aac;
            info.profile = info.asc ? info.asc->profile() : e.object_type - 0x65u;   // 0x66 Main 1, 0x67 LC 2, 0x68 SSR 3
            if (info.asc) take_asc(info, *info.asc);
        } else if (e.object_type == 0x69 || e.object_type == 0x6B) {
            info.wants_first_sample = true;
            if (e.has_decoder_specific_info) {
                add_issue(issues, Severity::Info, entry.esds->offset, epath, "a DecoderSpecificInfo behind MPEG audio is not defined; ignored");
            }
            if (first_sample) {
                const std::vector<std::byte> head = read_range(src, *first_sample, 4);
                if (const auto m = parse_mpeg_audio_sample(head, e.object_type, first_sample->offset, path + "/sample 1", issues)) {
                    take_mpeg(info, *m);
                    info.codec = codec_of_layer(m->layer);
                }
            }
        } else {
            add_issue(issues, Severity::Info, entry.esds->offset, epath, "objectTypeIndication " + hex(e.object_type) + " is not read as audio; the codec is Other");
        }
        return info;
    }

    if (format == kMp3Qt || format == kMs55) {
        info.wants_first_sample = true;
        if (first_sample) {
            const std::vector<std::byte> head = read_range(src, *first_sample, 4);
            if (const auto m = parse_mpeg_audio_sample(head, 0, first_sample->offset, path + "/sample 1", issues)) take_mpeg(info, *m);
        }
        return info;
    }

    auto missing = [&](const char* box) { add_issue(issues, Severity::Warning, at, path, std::string("the entry has no '") + box + "'"); };
    if (format == kAc3) {
        if (!entry.dac3) return missing("dac3"), info;
        info.ac3 = parse_dac3(read_range(src, *entry.dac3, kHeadCap), entry.dac3->offset, path + "/dac3", issues);
        if (info.ac3) {
            info.sample_rate = info.ac3->sample_rate;
            info.channels = info.ac3->channels;
            info.nominal_bit_rate = info.ac3->bit_rate;
        }
    } else if (format == kEc3) {
        if (!entry.dec3) return missing("dec3"), info;
        info.eac3 = parse_dec3(read_range(src, *entry.dec3, kHeadCap), entry.dec3->offset, path + "/dec3", issues);
        if (info.eac3) {
            info.sample_rate = info.eac3->sample_rate;
            info.channels = info.eac3->channels;
            info.nominal_bit_rate = info.eac3->bit_rate;
        }
    } else if (format == kOpus) {
        if (!entry.dops) return missing("dOps"), info;
        info.opus = parse_dops(read_range(src, *entry.dops, kOpusCap), entry.dops->offset, path + "/dOps", issues);
        if (info.opus) {
            info.sample_rate = 48000;   // Opus in ISOBMFF is always 48 kHz (digest 4.5); InputSampleRate is informational
            info.channels = info.opus->output_channel_count;
        }
    } else if (format == kFlac) {
        if (!entry.dfla) return missing("dfLa"), info;
        info.flac = parse_dfla(read_range(src, *entry.dfla, 4 + 4 + 34), entry.dfla->offset, path + "/dfLa", issues);
        if (info.flac) {
            info.sample_rate = info.flac->stream_info.sample_rate;
            info.channels = info.flac->stream_info.channels;
            info.bits = info.flac->stream_info.bits;
        }
    } else if (format == kAlac) {
        if (!entry.alac) return missing("alac"), info;
        info.alac = parse_alac(read_range(src, *entry.alac, kHeadCap), entry.chan, entry.alac->offset, path + "/alac", issues);
        if (info.alac) {
            info.sample_rate = info.alac->sample_rate;
            info.channels = info.alac->channels;
            info.bits = info.alac->bit_depth;
            info.nominal_bit_rate = info.alac->avg_bit_rate;
        }
    }
    return info;
}

}  // namespace ag4
