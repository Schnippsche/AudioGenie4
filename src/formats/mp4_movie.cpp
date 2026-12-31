// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/mp4_movie.hpp"

#include "core/checked.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>

namespace ag4 {
namespace {

constexpr uint32_t kTkhd = mp4_type("tkhd");
constexpr uint32_t kMdhd = mp4_type("mdhd");
constexpr uint32_t kHdlr = mp4_type("hdlr");
constexpr uint32_t kElst = mp4_type("elst");
constexpr uint32_t kEdts = mp4_type("edts");
constexpr uint32_t kTref = mp4_type("tref");
constexpr uint32_t kMdia = mp4_type("mdia");
constexpr uint32_t kMinf = mp4_type("minf");
constexpr uint32_t kDinf = mp4_type("dinf");
constexpr uint32_t kDref = mp4_type("dref");
constexpr uint32_t kStbl = mp4_type("stbl");
constexpr uint32_t kStsd = mp4_type("stsd");
constexpr uint32_t kStts = mp4_type("stts");
constexpr uint32_t kStsc = mp4_type("stsc");
constexpr uint32_t kStsz = mp4_type("stsz");
constexpr uint32_t kStz2 = mp4_type("stz2");
constexpr uint32_t kStco = mp4_type("stco");
constexpr uint32_t kCo64 = mp4_type("co64");
constexpr uint32_t kTrak = mp4_type("trak");
constexpr uint32_t kMhlr = mp4_type("mhlr");
constexpr uint32_t kDhlr = mp4_type("dhlr");
constexpr uint32_t kUrl = mp4_type("url ");
constexpr uint32_t kUrn = mp4_type("urn ");
constexpr uint32_t kEsds = mp4_type("esds");
constexpr uint32_t kDac3 = mp4_type("dac3");
constexpr uint32_t kDec3 = mp4_type("dec3");
constexpr uint32_t kDops = mp4_type("dOps");
constexpr uint32_t kDfla = mp4_type("dfLa");
constexpr uint32_t kAlac = mp4_type("alac");
constexpr uint32_t kWave = mp4_type("wave");
constexpr uint32_t kSinf = mp4_type("sinf");
constexpr uint32_t kFrma = mp4_type("frma");
constexpr uint32_t kChan = mp4_type("chan");

constexpr size_t kWindow = 16384;        // the largest read of a table
constexpr size_t kStringCap = 4096;      // longest string (handler name, URL) kept

unsigned u8(std::byte b) noexcept { return static_cast<unsigned>(b); }
uint16_t rd16(const std::byte* p) noexcept { return static_cast<uint16_t>((u8(p[0]) << 8) | u8(p[1])); }
uint32_t rd32(const std::byte* p) noexcept { return (u8(p[0]) << 24) | (u8(p[1]) << 16) | (u8(p[2]) << 8) | u8(p[3]); }
uint64_t rd64(const std::byte* p) noexcept { return (static_cast<uint64_t>(rd32(p)) << 32) | rd32(p + 4); }

// The first `n` bytes of a box payload (fewer if it is shorter).
std::vector<std::byte> head_of(const ByteSource& src, const Mp4Box& b, uint64_t n) {
    std::vector<std::byte> head(static_cast<size_t>(std::min(n, b.payload.length)));
    read_exact(src, b.payload.offset, head);   // the callers read at fixed places: a file that gives fewer bytes than it has is Failure(Truncated)
    return head;
}

void add_issue(Mp4Issues& issues, Severity severity, uint64_t position, const std::string& path, std::string text) {
    issues.push_back(Mp4Issue{severity, position, path, std::move(text)});
}

std::string hex32(uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "0x%X", static_cast<unsigned>(v));
    return buf;
}

// Reports "<box> too short" and returns false if the payload is shorter than `need`.
bool require_size(const Mp4Box& b, uint64_t need, const std::string& path, Mp4Issues& issues, const char* what) {
    if (b.payload.length >= need) return true;
    add_issue(issues, Severity::Warning, b.range.offset, path,
              std::string("'") + what + "' has " + std::to_string(b.payload.length) + " bytes, " + std::to_string(need) + " are needed; not read");
    return false;
}

// A range of a table read through windows of 16 KiB; offsets are relative to the start of the range.
class TableWindow {
public:
    TableWindow(const ByteSource& src, ByteRange range) noexcept : src_(src), range_(range) {}

    // `n` bytes at `rel`, valid until the next call; nullptr if they lie outside the range or the source did not deliver them.
    const std::byte* get(uint64_t rel, size_t n) {
        if (rel > range_.length || range_.length - rel < n) return nullptr;
        const uint64_t abs = range_.offset + rel;
        if (!have_ || abs < chunk_.offset || abs + n > chunk_.end()) {
            chunk_ = read_chunk(src_, abs, static_cast<size_t>(std::min<uint64_t>(range_.length - rel, kWindow)));
            have_ = true;
            if (chunk_.data.size() < n) return nullptr;
        }
        return chunk_.data.data() + (abs - chunk_.offset);
    }

    // The bytes from `rel` on that are in memory.
    uint64_t held(uint64_t rel) const noexcept {
        const uint64_t abs = range_.offset + rel;
        return have_ && abs >= chunk_.offset && abs < chunk_.end() ? chunk_.end() - abs : 0;
    }

private:
    const ByteSource& src_;
    ByteRange range_;
    Chunk chunk_;
    bool have_ = false;
};

// The Macintosh language codes of QTFF "Language code values" (digest 3.4).
struct MacLanguage {
    uint16_t code;
    const char* name;
};
constexpr MacLanguage kMacLanguages[] = {
    {0, "English"}, {1, "French"}, {2, "German"}, {3, "Italian"}, {4, "Dutch"}, {5, "Swedish"}, {6, "Spanish"}, {7, "Danish"}, {8, "Portuguese"},
    {9, "Norwegian"}, {10, "Hebrew"}, {11, "Japanese"}, {12, "Arabic"}, {13, "Finnish"}, {14, "Greek"}, {15, "Icelandic"}, {16, "Maltese"},
    {17, "Turkish"}, {18, "Croatian"}, {19, "Traditional Chinese"}, {20, "Urdu"}, {21, "Hindi"}, {22, "Thai"}, {23, "Korean"}, {24, "Lithuanian"},
    {25, "Polish"}, {26, "Hungarian"}, {27, "Estonian"}, {28, "Latvian"}, {29, "Sami"}, {30, "Faroese"}, {31, "Farsi"}, {32, "Russian"},
    {33, "Simplified Chinese"}, {34, "Flemish"}, {35, "Irish"}, {36, "Albanian"}, {37, "Romanian"}, {38, "Czech"}, {39, "Slovak"}, {40, "Slovenian"},
    {41, "Yiddish"}, {42, "Serbian"}, {43, "Macedonian"}, {44, "Bulgarian"}, {45, "Ukrainian"}, {46, "Belarusian"}, {47, "Uzbek"}, {48, "Kazakh"},
    {49, "Azerbaijani"}, {50, "AzerbaijanAr"}, {51, "Armenian"}, {52, "Georgian"}, {53, "Moldavian"}, {54, "Kirghiz"}, {55, "Tajiki"},
    {56, "Turkmen"}, {57, "Mongolian"}, {58, "MongolianCyr"}, {59, "Pashto"}, {60, "Kurdish"}, {61, "Kashmiri"}, {62, "Sindhi"}, {63, "Tibetan"},
    {64, "Nepali"}, {65, "Sanskrit"}, {66, "Marathi"}, {67, "Bengali"}, {68, "Assamese"}, {69, "Gujarati"}, {70, "Punjabi"}, {71, "Oriya"},
    {72, "Malayalam"}, {73, "Kannada"}, {74, "Tamil"}, {75, "Telugu"}, {76, "Sinhala"}, {77, "Burmese"}, {78, "Khmer"}, {79, "Lao"},
    {80, "Vietnamese"}, {81, "Indonesian"}, {82, "Tagalog"}, {83, "MalayRoman"}, {84, "MalayArabic"}, {85, "Amharic"}, {87, "Galla/Oromo"},
    {88, "Somali"}, {89, "Swahili"}, {90, "Kinyarwanda"}, {91, "Rundi"}, {92, "Nyanja"}, {93, "Malagasy"}, {94, "Esperanto"}, {128, "Welsh"},
    {129, "Basque"}, {130, "Catalan"}, {131, "Latin"}, {132, "Quechua"}, {133, "Guarani"}, {134, "Aymara"}, {135, "Tatar"}, {136, "Uighur"},
    {137, "Dzongkha"}, {138, "Javanese Roman"},
};

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------------------------
// Languages
// ---------------------------------------------------------------------------------------------------------------------------------------

const char* mp4_mac_language_name(uint16_t mac) noexcept {
    for (const MacLanguage& l : kMacLanguages) {
        if (l.code == mac) return l.name;
    }
    return nullptr;
}

Mp4Language mp4_language(uint16_t raw) noexcept {
    Mp4Language l;
    l.raw = raw;
    if (raw == 0x7FFF) {
        l.kind = Mp4LanguageKind::Unspecified;
        return l;
    }
    if (raw < 0x400) {
        l.kind = Mp4LanguageKind::Macintosh;
        l.mac = raw;
        return l;
    }
    l.kind = Mp4LanguageKind::Invalid;
    if ((raw & 0x8000) != 0) return l;   // the pad bit
    std::string code;
    for (int shift = 10; shift >= 0; shift -= 5) {
        const unsigned v = (raw >> shift) & 0x1F;
        if (v < 1 || v > 26) return l;
        code += static_cast<char>(0x60 + v);
    }
    l.kind = Mp4LanguageKind::Iso;
    l.code = std::move(code);
    return l;
}

void mp4_issue_diagnostics(const Mp4Issues& issues, Diagnostics& out) {
    for (const Mp4Issue& i : issues) out.add(i.severity, i.position, i.path, i.text);
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// The headers
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

// Version byte of a header box: 0 or 1, else an issue.  `ok` false then.
bool header_version(const std::vector<std::byte>& h, const Mp4Box& box, const std::string& path, Mp4Issues& issues, const char* what, unsigned& version) {
    if (h.empty()) {
        add_issue(issues, Severity::Warning, box.range.offset, path, std::string("'") + what + "' is empty; not read");
        return false;
    }
    version = u8(h[0]);
    if (version > 1) {
        add_issue(issues, Severity::Warning, box.range.offset, path, std::string("'") + what + "' has version " + std::to_string(version) + ", only 0 and 1 are defined; not read");
        return false;
    }
    return true;
}

}  // namespace

std::optional<Mp4MovieHeader> read_mvhd(const ByteSource& src, const Mp4Box& box, const std::string& path, Mp4Issues& issues) {
    if (box.problem != Mp4Problem::None) return std::nullopt;
    const std::vector<std::byte> h = head_of(src, box, 112);
    unsigned version = 0;
    if (!header_version(h, box, path, issues, "mvhd", version)) return std::nullopt;
    if (!require_size(box, version == 0 ? 100 : 112, path, issues, "mvhd")) return std::nullopt;
    const std::byte* p = h.data() + 4;
    Mp4MovieHeader m;
    m.version = static_cast<uint8_t>(version);
    if (version == 0) {
        m.creation_time = rd32(p);
        m.modification_time = rd32(p + 4);
        m.timescale = rd32(p + 8);
        m.duration = rd32(p + 12);
        m.duration_unknown = m.duration == 0xFFFFFFFFull;
        p += 16;
    } else {
        m.creation_time = rd64(p);
        m.modification_time = rd64(p + 8);
        m.timescale = rd32(p + 16);
        m.duration = rd64(p + 20);
        m.duration_unknown = m.duration == UINT64_MAX;
        p += 28;
    }
    m.rate = static_cast<int32_t>(rd32(p));
    m.volume = static_cast<int16_t>(rd16(p + 4));
    // 10 reserved bytes, the matrix (36), six preview/poster/selection/current-time words (24)
    m.next_track_id = rd32(p + 6 + 10 + 36 + 24);
    if (m.timescale == 0) add_issue(issues, Severity::Warning, box.range.offset, path, "'mvhd' has the timescale 0");
    return m;
}

std::optional<Mp4TrackHeader> read_tkhd(const ByteSource& src, const Mp4Box& box, const std::string& path, Mp4Issues& issues) {
    if (box.problem != Mp4Problem::None) return std::nullopt;
    const std::vector<std::byte> h = head_of(src, box, 96);
    unsigned version = 0;
    if (!header_version(h, box, path, issues, "tkhd", version)) return std::nullopt;
    if (!require_size(box, version == 0 ? 84 : 96, path, issues, "tkhd")) return std::nullopt;
    Mp4TrackHeader t;
    t.version = static_cast<uint8_t>(version);
    t.flags = rd32(h.data()) & 0xFFFFFF;
    t.enabled = (t.flags & 1) != 0;
    const std::byte* p = h.data() + 4;
    if (version == 0) {
        t.creation_time = rd32(p);
        t.modification_time = rd32(p + 4);
        t.track_id = rd32(p + 8);
        t.duration = rd32(p + 16);
        t.duration_unknown = t.duration == 0xFFFFFFFFull;
        p += 20;
    } else {
        t.creation_time = rd64(p);
        t.modification_time = rd64(p + 8);
        t.track_id = rd32(p + 16);
        t.duration = rd64(p + 24);
        t.duration_unknown = t.duration == UINT64_MAX;
        p += 32;
    }
    p += 8;   // reserved
    t.layer = static_cast<int16_t>(rd16(p));
    t.alternate_group = static_cast<int16_t>(rd16(p + 2));
    t.volume = static_cast<int16_t>(rd16(p + 4));
    p += 8 + 36;   // volume, reserved, the matrix
    t.width = static_cast<int32_t>(rd32(p));
    t.height = static_cast<int32_t>(rd32(p + 4));
    if (t.track_id == 0) add_issue(issues, Severity::Warning, box.range.offset, path, "'tkhd' has the track ID 0, which is not allowed");
    return t;
}

std::optional<Mp4MediaHeader> read_mdhd(const ByteSource& src, const Mp4Box& box, const std::string& path, Mp4Issues& issues) {
    if (box.problem != Mp4Problem::None) return std::nullopt;
    const std::vector<std::byte> h = head_of(src, box, 36);
    unsigned version = 0;
    if (!header_version(h, box, path, issues, "mdhd", version)) return std::nullopt;
    if (!require_size(box, version == 0 ? 24 : 36, path, issues, "mdhd")) return std::nullopt;
    const std::byte* p = h.data() + 4;
    Mp4MediaHeader m;
    m.version = static_cast<uint8_t>(version);
    if (version == 0) {
        m.creation_time = rd32(p);
        m.modification_time = rd32(p + 4);
        m.timescale = rd32(p + 8);
        m.duration = rd32(p + 12);
        m.duration_unknown = m.duration == 0xFFFFFFFFull;
        p += 16;
    } else {
        m.creation_time = rd64(p);
        m.modification_time = rd64(p + 8);
        m.timescale = rd32(p + 16);
        m.duration = rd64(p + 20);
        m.duration_unknown = m.duration == UINT64_MAX;
        p += 28;
    }
    m.language_raw = rd16(p);
    m.language = mp4_language(m.language_raw);
    m.quality = rd16(p + 2);
    if (m.timescale == 0) add_issue(issues, Severity::Warning, box.range.offset, path, "'mdhd' has the timescale 0");
    if (m.language.kind == Mp4LanguageKind::Invalid) {
        add_issue(issues, Severity::Warning, box.range.offset, path, "'mdhd' has the language code " + hex32(m.language_raw) + ", which is not three letters a-z");
    }
    return m;
}

std::optional<Mp4EditList> read_elst(const ByteSource& src, const Mp4Box& box, const std::string& path, Mp4Issues& issues) {
    if (box.problem != Mp4Problem::None) return std::nullopt;
    const std::vector<std::byte> h = head_of(src, box, 8);
    unsigned version = 0;
    if (!header_version(h, box, path, issues, "elst", version)) return std::nullopt;
    if (!require_size(box, 8, path, issues, "elst")) return std::nullopt;
    Mp4EditList e;
    e.version = static_cast<uint8_t>(version);
    e.declared_entries = rd32(h.data() + 4);
    const uint64_t entry_size = version == 0 ? 12 : 20;
    const uint64_t room = (box.payload.length - 8) / entry_size;
    const uint64_t n = std::min<uint64_t>(e.declared_entries, room);
    if (n < e.declared_entries) {
        add_issue(issues, Severity::Warning, box.range.offset, path,
                  "'elst' declares " + std::to_string(e.declared_entries) + " entries but the box holds " + std::to_string(room));
    } else if (box.payload.length - 8 > n * entry_size) {
        add_issue(issues, Severity::Info, box.range.offset, path, "'elst' has " + std::to_string(box.payload.length - 8 - n * entry_size) + " bytes behind its entries");
    }
    const Chunk c = read_chunk(src, box.payload.offset + 8, static_cast<size_t>(n * entry_size));
    const size_t have = c.data.size() / static_cast<size_t>(entry_size);
    bool bad_rate = false;
    for (size_t i = 0; i < have; ++i) {
        const std::byte* p = c.data.data() + i * entry_size;
        Mp4Edit ed;
        if (version == 0) {
            ed.segment_duration = rd32(p);
            ed.media_time = static_cast<int32_t>(rd32(p + 4));
            ed.media_rate = static_cast<int32_t>(rd32(p + 8));
        } else {
            ed.segment_duration = rd64(p);
            ed.media_time = static_cast<int64_t>(rd64(p + 8));
            ed.media_rate = static_cast<int32_t>(rd32(p + 16));
        }
        if (ed.media_rate <= 0) bad_rate = true;
        e.edits.push_back(ed);
    }
    if (bad_rate) add_issue(issues, Severity::Warning, box.range.offset, path, "'elst' has an edit whose media rate is zero or negative");
    if (!e.edits.empty() && e.edits.back().empty()) add_issue(issues, Severity::Warning, box.range.offset, path, "the last edit of 'elst' is empty");
    return e;
}

std::optional<Mp4Handler> read_hdlr(const ByteSource& src, const Mp4Box& box, bool quicktime, const std::string& path, Mp4Issues& issues) {
    if (box.problem != Mp4Problem::None) return std::nullopt;
    if (!require_size(box, 24, path, issues, "hdlr")) return std::nullopt;
    const std::vector<std::byte> h = head_of(src, box, 24 + kStringCap);
    Mp4Handler hd;
    const std::byte* p = h.data() + 4;
    hd.component_type = rd32(p);
    hd.handler_type = rd32(p + 4);
    hd.manufacturer = rd32(p + 8);
    hd.component_flags = rd32(p + 12);
    hd.component_flags_mask = rd32(p + 16);
    const bool qt_type = hd.component_type == kMhlr || hd.component_type == kDhlr;
    const bool counted = quicktime && qt_type;
    if (quicktime && !qt_type && hd.component_type != 0) {
        add_issue(issues, Severity::Warning, box.range.offset, path,
                  "'hdlr' in a QuickTime file has the component type " + hex32(hd.component_type) + ", neither 'mhlr' nor 'dhlr' nor the ISO value 0");
    } else if (!quicktime && qt_type) {
        add_issue(issues, Severity::Info, box.range.offset, path, "'hdlr' has the QuickTime layout in a file without the brand 'qt  '; the name is read as an ISO name");
    }
    const uint64_t rest = box.payload.length - 24;
    const std::byte* name = h.data() + 24;
    const size_t have = h.size() - 24;
    if (rest == 0) return hd;
    if (counted) {
        hd.name_form = Mp4NameForm::Counted;
        const size_t n = u8(name[0]);
        const size_t behind = static_cast<size_t>(std::min<uint64_t>(rest - 1, have - 1));
        if (n > behind) {
            add_issue(issues, Severity::Warning, box.range.offset, path,
                      "'hdlr' has a counted name of " + std::to_string(n) + " bytes but only " + std::to_string(behind) + " follow the count");
        } else if (n < rest - 1) {
            add_issue(issues, Severity::Info, box.range.offset, path,
                      "'hdlr' has a counted name of " + std::to_string(n) + " bytes in a box with " + std::to_string(rest - 1) + " bytes behind the count");
        }
        hd.name.assign(reinterpret_cast<const char*>(name + 1), std::min(n, behind));
    } else {
        hd.name_form = Mp4NameForm::NulTerminated;
        const std::byte* nul = std::find(name, name + have, std::byte{0});
        if (nul == name + have && rest <= have) {
            add_issue(issues, Severity::Warning, box.range.offset, path, "the name of 'hdlr' is not terminated");
        } else if (nul == name + have) {
            add_issue(issues, Severity::Info, box.range.offset, path, "the name of 'hdlr' is longer than " + std::to_string(kStringCap) + " bytes; cut");
        }
        hd.name.assign(reinterpret_cast<const char*>(name), static_cast<size_t>(nul - name));
    }
    return hd;
}

std::vector<Mp4TrackReference> read_tref(const ByteSource& src, const Mp4Box& tref, const std::string& path, Mp4Issues& issues) {
    std::vector<Mp4TrackReference> out;
    for (const Mp4Box& c : tref.children) {
        if (c.problem != Mp4Problem::None) continue;
        Mp4TrackReference r;
        r.type = c.type;
        if (c.payload.length % 4 != 0) {
            add_issue(issues, Severity::Warning, c.range.offset, path + "/" + mp4_type_name(c.type),
                      "the reference '" + mp4_type_name(c.type) + "' has " + std::to_string(c.payload.length) + " bytes, not a multiple of 4");
        }
        const Chunk d = read_chunk(src, c.payload.offset, static_cast<size_t>(std::min<uint64_t>(c.payload.length, 4096)));
        for (size_t i = 0; i + 4 <= d.data.size(); i += 4) r.track_ids.push_back(rd32(d.data.data() + i));
        out.push_back(std::move(r));
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// dref and stsd
// ---------------------------------------------------------------------------------------------------------------------------------------

std::vector<Mp4DataRef> read_dref(const ByteSource& src, const Mp4Box& dref, const std::string& path, Mp4Issues& issues) {
    std::vector<Mp4DataRef> out;
    if (!dref.container) return out;
    for (const Mp4Box& c : dref.children) {
        if (c.problem != Mp4Problem::None) continue;
        if (c.payload.length < 4) {
            add_issue(issues, Severity::Warning, c.range.offset, path + "/" + mp4_type_name(c.type), "a data reference has no version and flags; not read");
            continue;
        }
        const std::vector<std::byte> h = head_of(src, c, 4 + kStringCap);
        Mp4DataRef r;
        r.type = c.type;
        r.flags = rd32(h.data()) & 0xFFFFFF;
        r.self = (r.flags & 1) != 0;
        r.elsewhere = !r.self && h.size() > 4 && !((c.type == kUrl || c.type == kUrn) && h[4] == std::byte{0});
        if ((c.type == kUrl || c.type == kUrn) && h.size() > 4) {
            const std::byte* s = h.data() + 4;
            const std::byte* nul = std::find(s, h.data() + h.size(), std::byte{0});
            r.location.assign(reinterpret_cast<const char*>(s), static_cast<size_t>(nul - s));
        }
        out.push_back(std::move(r));
    }
    const std::vector<std::byte> h = head_of(src, dref, 8);
    if (h.size() >= 8 && rd32(h.data() + 4) != out.size()) {
        add_issue(issues, Severity::Warning, dref.range.offset, path, "'dref' declares " + std::to_string(rd32(h.data() + 4)) + " entries, " + std::to_string(out.size()) + " found");
    }
    return out;
}

namespace {

constexpr uint64_t kAudioFixed = 28;        // behind the entry header: the AudioSampleEntry up to and including the 16.16 rate
constexpr uint64_t kAudioV1Fixed = 44;
constexpr uint64_t kAudioV2Fixed = 64;

void set_range(std::optional<ByteRange>& slot, const Mp4Box& b) {
    if (!slot) slot = b.payload;
}

void read_extension(const ByteSource& src, const Mp4Box& c, Mp4SampleEntry& e, const std::string& path, Mp4Issues& issues, bool in_wave) {
    if (c.problem != Mp4Problem::None) return;
    switch (c.type) {
        case kEsds: set_range(e.esds, c); break;
        case kDac3: set_range(e.dac3, c); break;
        case kDec3: set_range(e.dec3, c); break;
        case kDops: set_range(e.dops, c); break;
        case kDfla: set_range(e.dfla, c); break;
        case kAlac: set_range(e.alac, c); break;
        case kFrma: {
            std::optional<uint32_t>& slot = in_wave ? e.wave_format : e.sinf_format;
            if (c.payload.length < 4) {
                add_issue(issues, Severity::Warning, c.range.offset, path + "/frma", "'frma' has no format; not read");
            } else if (!slot) {
                slot = rd32(head_of(src, c, 4).data());
            }
            break;
        }
        case kChan: {
            if (e.chan) break;
            if (c.payload.length < 16) {
                add_issue(issues, Severity::Warning, c.range.offset, path + "/chan", "'chan' has " + std::to_string(c.payload.length) + " bytes, 16 are needed; not read");
                break;
            }
            const std::vector<std::byte> h = head_of(src, c, 16);
            e.chan = Mp4ChannelLayout{rd32(h.data() + 4), rd32(h.data() + 8), rd32(h.data() + 12)};
            break;
        }
        default: break;
    }
}

void read_audio_entry(const ByteSource& src, const Mp4Box& b, Mp4SampleEntry& e, const std::string& path, Mp4Issues& issues) {
    const uint64_t fixed = b.body.offset - b.payload.offset;
    const std::vector<std::byte> h = head_of(src, b, kAudioV2Fixed);
    e.audio = true;
    e.layout = fixed == kAudioFixed ? Mp4EntryLayout::Iso : (fixed == kAudioV1Fixed ? Mp4EntryLayout::QuickTimeV1 : Mp4EntryLayout::QuickTimeV2);
    const std::byte* p = h.data();
    e.version = rd16(p + 8);
    e.revision = rd16(p + 10);
    e.vendor = rd32(p + 12);
    e.channels = rd16(p + 16);
    e.sample_size = rd16(p + 18);
    e.compression_id = static_cast<int16_t>(rd16(p + 20));
    e.packet_size = rd16(p + 22);
    e.sample_rate_16_16 = rd32(p + 24);
    e.sample_rate = static_cast<double>(e.sample_rate_16_16) / 65536.0;
    if (e.layout == Mp4EntryLayout::Iso && e.version != 0) {
        add_issue(issues, Severity::Info, b.range.offset, path, "the sample entry '" + mp4_type_name(b.type) + "' has the entry version " + std::to_string(e.version) + "; only the 36 bytes of version 0 are read");
    }
    if (e.layout == Mp4EntryLayout::QuickTimeV1 && h.size() >= kAudioV1Fixed) {
        e.samples_per_packet = rd32(p + 28);
        e.bytes_per_packet = rd32(p + 32);
        e.bytes_per_frame = rd32(p + 36);
        e.bytes_per_sample = rd32(p + 40);
    }
    if (e.layout == Mp4EntryLayout::QuickTimeV2 && h.size() >= kAudioV2Fixed) {
        e.size_of_struct_only = rd32(p + 28);
        const uint64_t bits = rd64(p + 32);
        std::memcpy(&e.sample_rate, &bits, sizeof e.sample_rate);
        e.v2_channels = rd32(p + 40);
        e.const_bits_per_channel = rd32(p + 48);
        e.format_flags = rd32(p + 52);
        e.const_bytes_per_audio_packet = rd32(p + 56);
        e.const_lpcm_frames_per_audio_packet = rd32(p + 60);
        // always3, always16, alwaysMinus2, always0, always65536 and always7F000000 (QTFF "Sound sample description version 2")
        if (e.channels != 3 || e.sample_size != 16 || e.compression_id != -2 || e.packet_size != 0 || e.sample_rate_16_16 != 0x10000 || rd32(p + 44) != 0x7F000000) {
            add_issue(issues, Severity::Info, b.range.offset, path, "the sound description version 2 of '" + mp4_type_name(b.type) + "' does not have the constant fields QuickTime defines");
        }
    }
    // the extension boxes: directly below the entry first, then below `wave`; `sinf` holds the `frma` of an encrypted entry
    for (const Mp4Box& c : b.children) {
        read_extension(src, c, e, path, issues, false);
        if (c.problem == Mp4Problem::None && c.type == kSinf) {
            for (const Mp4Box& s : c.children) {
                if (s.type == kFrma) read_extension(src, s, e, path + "/sinf", issues, false);
            }
        }
    }
    for (const Mp4Box& c : b.children) {
        if (c.problem != Mp4Problem::None || c.type != kWave) continue;
        e.has_wave = true;
        for (const Mp4Box& w : c.children) read_extension(src, w, e, path + "/wave", issues, true);
        if (!c.children.empty() && c.children.back().type == 0 && c.children.back().problem == Mp4Problem::None) e.wave_terminated = true;
    }
}

}  // namespace

std::vector<Mp4SampleEntry> read_stsd(const ByteSource& src, const Mp4Box& stsd, bool soun, const std::string& path, Mp4Issues& issues) {
    std::vector<Mp4SampleEntry> out;
    if (!stsd.container) return out;
    for (const Mp4Box& c : stsd.children) {
        if (c.problem == Mp4Problem::TrailingZeros || c.problem == Mp4Problem::TrailingBytes) continue;
        Mp4SampleEntry e;
        e.format = c.type;
        e.range = c.range;
        if (c.payload.length >= 8) e.data_reference_index = rd16(head_of(src, c, 8).data() + 6);
        if (soun && c.container && c.problem == Mp4Problem::None) read_audio_entry(src, c, e, path + "/" + mp4_type_name(c.type), issues);
        out.push_back(std::move(e));
    }
    const std::vector<std::byte> h = head_of(src, stsd, 8);
    if (h.size() >= 8 && rd32(h.data() + 4) != out.size()) {
        add_issue(issues, Severity::Warning, stsd.range.offset, path, "'stsd' declares " + std::to_string(rd32(h.data() + 4)) + " entries, " + std::to_string(out.size()) + " found");
    }
    return out;
}

Mp4DataLocation Mp4Track::data_location() const noexcept {
    if (!has_dref || entries.empty()) return Mp4DataLocation::Unknown;
    bool unknown = false;
    bool external = false;
    for (const Mp4SampleEntry& e : entries) {
        const size_t idx = e.data_reference_index;
        if (idx == 0 || idx > data_refs.size()) unknown = true;
        else if (data_refs[idx - 1].elsewhere) external = true;
    }
    if (external) return Mp4DataLocation::External;
    return unknown ? Mp4DataLocation::Unknown : Mp4DataLocation::ThisFile;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// The sample tables
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

// The first box of the type; a second one is reported.
const Mp4Box* single(const std::vector<Mp4Box>& boxes, uint32_t type, const std::string& path, Mp4Issues& issues) {
    const std::vector<const Mp4Box*> v = find_boxes(boxes, type);
    if (v.size() > 1) add_issue(issues, Severity::Warning, v[1]->range.offset, path, "more than one '" + mp4_type_name(type) + "'; the first is used");
    return v.empty() ? nullptr : v.front();
}

// `count` entries of `entry_size` bytes behind `header` bytes: true if they fit the payload (else reported).
bool table_fits(const Mp4Box& b, uint64_t header, uint64_t entry_size, uint64_t count, const std::string& path, Mp4Issues& issues, const char* what) {
    const auto need = checked<uint64_t>(count) * entry_size + header;
    if (need.ok() && need.value() <= b.payload.length) return true;
    add_issue(issues, Severity::Warning, b.range.offset, path, std::string("'") + what + "' declares " + std::to_string(count) + " entries that do not fit its " + std::to_string(b.payload.length) + " bytes");
    return false;
}

}  // namespace

Mp4SampleTable read_sample_table(const ByteSource& src, const Mp4Box& stbl, size_t stsd_entries, Budget& budget, const std::string& path, Mp4Issues& issues) {
    Mp4SampleTable t;
    bool ok = true;
    auto fail = [&](Severity s, uint64_t pos, const std::string& p, std::string text) {
        add_issue(issues, s, pos, p, std::move(text));
        ok = false;
    };

    const Mp4Box* stts = single(stbl.children, kStts, path + "/stts", issues);
    const Mp4Box* stsc = single(stbl.children, kStsc, path + "/stsc", issues);
    const Mp4Box* stsz = single(stbl.children, kStsz, path + "/stsz", issues);
    const Mp4Box* stz2 = single(stbl.children, kStz2, path + "/stz2", issues);
    const Mp4Box* stco = single(stbl.children, kStco, path + "/stco", issues);
    const Mp4Box* co64 = single(stbl.children, kCo64, path + "/co64", issues);
    if (stts == nullptr) fail(Severity::Warning, stbl.range.offset, path, "'stbl' has no 'stts'");
    if (stsc == nullptr) fail(Severity::Warning, stbl.range.offset, path, "'stbl' has no 'stsc'");
    if (stsz == nullptr && stz2 == nullptr) fail(Severity::Warning, stbl.range.offset, path, "'stbl' has neither 'stsz' nor 'stz2'");
    if (stsz != nullptr && stz2 != nullptr) fail(Severity::Warning, stz2->range.offset, path, "'stbl' has both 'stsz' and 'stz2'");
    if (stco == nullptr && co64 == nullptr) fail(Severity::Warning, stbl.range.offset, path, "'stbl' has neither 'stco' nor 'co64'");
    if (stco != nullptr && co64 != nullptr) fail(Severity::Warning, co64->range.offset, path, "'stbl' has both 'stco' and 'co64'");

    // chunk offsets
    const Mp4Box* chunks = stco != nullptr ? stco : co64;
    if (chunks != nullptr && !(stco != nullptr && co64 != nullptr)) {
        const std::string p = path + (stco != nullptr ? "/stco" : "/co64");
        t.offsets_64 = stco == nullptr;
        t.stco = chunks->payload;
        if (!require_size(*chunks, 8, p, issues, t.offsets_64 ? "co64" : "stco")) {
            ok = false;
        } else {
            t.chunk_count = rd32(head_of(src, *chunks, 8).data() + 4);
            if (!table_fits(*chunks, 8, t.offsets_64 ? 8 : 4, t.chunk_count, p, issues, t.offsets_64 ? "co64" : "stco")) ok = false;
        }
    }

    // sample sizes
    if (stsz != nullptr && stz2 == nullptr) {
        const std::string p = path + "/stsz";
        t.stsz = stsz->payload;
        if (!require_size(*stsz, 12, p, issues, "stsz")) {
            ok = false;
        } else {
            const std::vector<std::byte> h = head_of(src, *stsz, 12);
            t.constant_size = rd32(h.data() + 4);
            t.stsz_samples = rd32(h.data() + 8);
            t.size_field_bits = t.constant_size != 0 ? 0 : 32;
            if (t.constant_size == 0 && !table_fits(*stsz, 12, 4, t.stsz_samples, p, issues, "stsz")) ok = false;
        }
    } else if (stz2 != nullptr && stsz == nullptr) {
        const std::string p = path + "/stz2";
        t.stsz = stz2->payload;
        if (!require_size(*stz2, 12, p, issues, "stz2")) {
            ok = false;
        } else {
            const std::vector<std::byte> h = head_of(src, *stz2, 12);
            const unsigned field = u8(h[7]);
            t.stsz_samples = rd32(h.data() + 8);
            if (field == 32) {   // Decision 6 (owner, 2026-10-15): read as the table of 'stsz', as FFmpeg does
                add_issue(issues, Severity::Info, stz2->range.offset, p, "'stz2' has the field size 32, which is not defined (4, 8, 16): read as 32-bit sizes");
            }
            if (field != 4 && field != 8 && field != 16 && field != 32) {
                fail(Severity::Warning, stz2->range.offset, p, "'stz2' has the field size " + std::to_string(field) + ", only 4, 8 and 16 are defined");
            } else {
                t.size_field_bits = static_cast<uint8_t>(field);
                const uint64_t bytes = field == 4 ? (static_cast<uint64_t>(t.stsz_samples) + 1) / 2 : static_cast<uint64_t>(t.stsz_samples) * (field / 8);
                if (12 + bytes > stz2->payload.length) {
                    fail(Severity::Warning, stz2->range.offset, p, "'stz2' declares " + std::to_string(t.stsz_samples) + " sizes that do not fit its " + std::to_string(stz2->payload.length) + " bytes");
                }
            }
        }
    }

    // the time-to-sample table: the sample count and the duration
    if (stts != nullptr) {
        const std::string p = path + "/stts";
        t.stts = stts->payload;
        if (!require_size(*stts, 8, p, issues, "stts")) {
            ok = false;
        } else {
            t.stts_entries = rd32(head_of(src, *stts, 8).data() + 4);
            if (!table_fits(*stts, 8, 8, t.stts_entries, p, issues, "stts")) {
                ok = false;
            } else {
                budget.mp4_sample_ranges.add(t.stts_entries);
                TableWindow w(src, t.stts);
                checked<uint64_t> samples = 0, duration = 0;
                bool truncated = false;
                for (uint64_t i = 0; i < t.stts_entries; ++i) {
                    const std::byte* e = w.get(8 + i * 8, 8);
                    if (e == nullptr) {
                        truncated = true;
                        break;
                    }
                    samples += rd32(e);
                    duration += checked<uint64_t>(rd32(e)) * rd32(e + 4);
                }
                if (truncated) {
                    fail(Severity::Warning, stts->range.offset, p, "'stts' could not be read to its end");
                } else if (!samples.ok() || !duration.ok()) {
                    fail(Severity::Warning, stts->range.offset, p, "the sample count or the duration of 'stts' overflows 64 bits");
                } else {
                    t.stts_samples = samples.value();
                    t.duration = duration.value();
                }
            }
        }
    }

    // the sample-to-chunk table: ascending runs inside the chunk count; the sample count they imply
    if (stsc != nullptr) {
        const std::string p = path + "/stsc";
        t.stsc = stsc->payload;
        if (!require_size(*stsc, 8, p, issues, "stsc")) {
            ok = false;
        } else {
            t.stsc_entries = rd32(head_of(src, *stsc, 8).data() + 4);
            if (!table_fits(*stsc, 8, 12, t.stsc_entries, p, issues, "stsc")) {
                ok = false;
            } else {
                budget.mp4_sample_ranges.add(t.stsc_entries);
                TableWindow w(src, t.stsc);
                checked<uint64_t> samples = 0;
                uint32_t prev_first = 0, prev_spc = 0;
                bool zero = false, not_one = false, descending = false, beyond = false, bad_desc = false, truncated = false, bad = false;
                for (uint64_t i = 0; i < t.stsc_entries; ++i) {
                    const std::byte* e = w.get(8 + i * 12, 12);
                    if (e == nullptr) {
                        truncated = true;
                        break;
                    }
                    const uint32_t first = rd32(e), spc = rd32(e + 4), desc = rd32(e + 8);
                    if (first == 0) {
                        zero = bad = true;
                    } else if (i == 0 && first != 1) {
                        not_one = bad = true;
                    }
                    if (i > 0 && first <= prev_first) descending = bad = true;
                    if (first > t.chunk_count) beyond = bad = true;
                    if (desc == 0 || desc > stsd_entries) bad_desc = true;
                    if (i > 0 && !bad) samples += checked<uint64_t>(first - prev_first) * prev_spc;
                    prev_first = first;
                    prev_spc = spc;
                }
                if (truncated) {
                    fail(Severity::Warning, stsc->range.offset, p, "'stsc' could not be read to its end");
                } else {
                    if (zero) fail(Severity::Warning, stsc->range.offset, p, "'stsc' has a run with the first chunk 0; chunks are numbered from 1");
                    if (not_one) fail(Severity::Warning, stsc->range.offset, p, "the first run of 'stsc' does not start at chunk 1");
                    if (descending) fail(Severity::Warning, stsc->range.offset, p, "the runs of 'stsc' are not in ascending order of their first chunk");
                    if (beyond) fail(Severity::Warning, stsc->range.offset, p, "'stsc' has a run that starts behind the last chunk (" + std::to_string(t.chunk_count) + " chunks)");
                    if (bad_desc) add_issue(issues, Severity::Warning, stsc->range.offset, p, "'stsc' refers to a sample description that does not exist (" + std::to_string(stsd_entries) + " in 'stsd')");
                    if (!bad && t.stsc_entries > 0) {
                        samples += checked<uint64_t>(static_cast<uint64_t>(t.chunk_count) + 1 - prev_first) * prev_spc;
                        if (!samples.ok()) fail(Severity::Warning, stsc->range.offset, p, "the sample count implied by 'stsc' overflows 64 bits");
                        else t.stsc_samples = samples.value();
                    }
                }
            }
        }
    }

    // one sample count in all tables
    if (ok) {
        if (t.stts_samples != t.stsz_samples || t.stsc_samples != t.stsz_samples) {
            fail(Severity::Warning, stbl.range.offset, path,
                 "the sample tables disagree on the sample count: 'stts' " + std::to_string(t.stts_samples) + ", 'stsc' " + std::to_string(t.stsc_samples) +
                     ", sizes " + std::to_string(t.stsz_samples));
        } else {
            t.sample_count = t.stsz_samples;
        }
    }
    t.usable = ok;
    return t;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// The movie
// ---------------------------------------------------------------------------------------------------------------------------------------

uint64_t mp4_issues_memory(const Mp4Issues& issues, size_t from) {
    uint64_t n = 0;
    for (size_t i = from; i < issues.size(); ++i) n += memory_bytes<Mp4Issue>() + issues[i].path.size() + issues[i].text.size();
    return n;
}

uint64_t mp4_track_memory(const Mp4Track& t) {
    uint64_t n = memory_bytes<Mp4Track>() + mp4_issues_memory(t.issues);
    if (t.handler) n += t.handler->name.size();
    if (t.edit_list) n += memory_bytes<Mp4Edit>(t.edit_list->edits.size());
    for (const Mp4TrackReference& r : t.references) n += memory_bytes<Mp4TrackReference>() + memory_bytes<uint32_t>(r.track_ids.size());
    for (const Mp4DataRef& d : t.data_refs) n += memory_bytes<Mp4DataRef>() + d.location.size();
    n += memory_bytes<Mp4SampleEntry>(t.entries.size());
    return n;
}

namespace {

Mp4Track read_track(const ByteSource& src, const Mp4Box& trak, bool quicktime, Budget& budget, const std::string& path) {
    Mp4Track t;
    t.range = trak.range;
    Mp4Issues& is = t.issues;
    if (const Mp4Box* b = find_box(trak.children, kTkhd)) t.header = read_tkhd(src, *b, path + "/tkhd", is);
    else add_issue(is, Severity::Warning, trak.range.offset, path, "'trak' has no 'tkhd'");

    if (const Mp4Box* tr = find_box(trak.children, kTref)) t.references = read_tref(src, *tr, path + "/tref", is);
    if (const Mp4Box* edts = find_box(trak.children, kEdts)) {
        if (const Mp4Box* e = find_box(edts->children, kElst)) t.edit_list = read_elst(src, *e, path + "/edts/elst", is);
    }

    const Mp4Box* mdia = find_box(trak.children, kMdia);
    if (mdia == nullptr) {
        add_issue(is, Severity::Warning, trak.range.offset, path, "'trak' has no 'mdia'");
        return t;
    }
    const std::string mp = path + "/mdia";
    if (const Mp4Box* b = find_box(mdia->children, kMdhd)) t.media = read_mdhd(src, *b, mp + "/mdhd", is);
    else add_issue(is, Severity::Warning, mdia->range.offset, mp, "'mdia' has no 'mdhd'");
    if (const Mp4Box* b = find_box(mdia->children, kHdlr)) t.handler = read_hdlr(src, *b, quicktime, mp + "/hdlr", is);
    else add_issue(is, Severity::Warning, mdia->range.offset, mp, "'mdia' has no 'hdlr'");

    const Mp4Box* minf = find_box(mdia->children, kMinf);
    if (minf == nullptr) {
        add_issue(is, Severity::Warning, mdia->range.offset, mp, "'mdia' has no 'minf'");
        return t;
    }
    const std::string fp = mp + "/minf";
    const Mp4Box* dinf = find_box(minf->children, kDinf);
    const Mp4Box* dref = dinf != nullptr ? find_box(dinf->children, kDref) : nullptr;
    if (dref != nullptr) {
        t.has_dref = true;
        t.data_refs = read_dref(src, *dref, fp + "/dinf/dref", is);
    } else {
        add_issue(is, Severity::Warning, minf->range.offset, fp, "'minf' has no 'dref'; where the data are is unknown");
    }

    const Mp4Box* stbl = find_box(minf->children, kStbl);
    if (stbl == nullptr) {
        add_issue(is, Severity::Warning, minf->range.offset, fp, "'minf' has no 'stbl'");
        return t;
    }
    const std::string sp = fp + "/stbl";
    if (const Mp4Box* stsd = find_box(stbl->children, kStsd)) t.entries = read_stsd(src, *stsd, t.is_audio(), sp + "/stsd", is);
    else add_issue(is, Severity::Warning, stbl->range.offset, sp, "'stbl' has no 'stsd'");
    t.table = read_sample_table(src, *stbl, t.entries.size(), budget, sp, is);
    return t;
}

}  // namespace

Mp4Track read_mp4_track(const ByteSource& src, const Mp4Box& trak, bool quicktime, Budget& budget, const std::string& path) {
    Mp4Track t = read_track(src, trak, quicktime, budget, path);
    budget.memory.add(mp4_track_memory(t));   // a track is bounded by its boxes (charged by the walk); its estimate is charged once it is read
    return t;
}

Mp4Movie read_mp4_movie(const ByteSource& src, const Mp4Box& moov, bool quicktime, Budget& budget) {
    Mp4Movie m;
    if (const Mp4Box* b = find_box(moov.children, mp4_type("mvhd"))) m.header = read_mvhd(src, *b, "moov/mvhd", m.issues);
    else add_issue(m.issues, Severity::Warning, moov.range.offset, "moov", "'moov' has no 'mvhd'");
    budget.memory.add(mp4_issues_memory(m.issues));
    for (const Mp4Box& c : moov.children) {
        if (c.type != kTrak || c.problem != Mp4Problem::None) continue;
        m.tracks.push_back(read_mp4_track(src, c, quicktime, budget));
    }
    return m;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Locating the samples
// ---------------------------------------------------------------------------------------------------------------------------------------

class Mp4SampleCursor::Impl {
public:
    Impl(const ByteSource& src, const Mp4SampleTable& t) : stts(src, t.stts), stsc(src, t.stsc), stsz(src, t.stsz), stco(src, t.stco) {}
    TableWindow stts, stsc, stsz, stco;
    uint64_t stts_pos = 0;        // the next stts entry
    uint32_t stts_left = 0;       // samples left in the current entry
    uint32_t stts_delta = 0;
    uint64_t run = 0;             // the current stsc entry
    bool run_loaded = false;
    uint32_t run_spc = 0, run_desc = 0;
    uint64_t next_first = 0;      // first chunk of the next run (chunk_count + 1 behind the last)
    uint64_t chunk = 0;           // 1-based, 0 before the first
    uint32_t left_in_chunk = 0;
    uint64_t pos_in_chunk = 0;    // absolute offset of the next sample of the chunk
};

Mp4SampleCursor::Mp4SampleCursor(const ByteSource& src, const Mp4SampleTable& table, Budget& budget)
    : src_(src), table_(table), budget_(budget), impl_(std::make_unique<Impl>(src, table)) {}

Mp4SampleCursor::~Mp4SampleCursor() = default;

bool Mp4SampleCursor::next(Mp4Sample& out) {
    if (problem_ != Mp4SampleProblem::None) return false;
    const Mp4SampleTable& t = table_;
    if (!t.usable) {
        problem_ = Mp4SampleProblem::TableUnusable;
        return false;
    }
    if (index_ >= t.sample_count) return false;
    auto fail = [&](Mp4SampleProblem p) {
        problem_ = p;
        return false;
    };
    Impl& s = *impl_;
    budget_.mp4_sample_ranges.add(1);

    // to a chunk that has samples left
    while (s.left_in_chunk == 0) {
        ++s.chunk;
        if (s.chunk > t.chunk_count) return fail(Mp4SampleProblem::TableUnusable);
        if (!s.run_loaded || (s.chunk >= s.next_first && s.run + 1 < t.stsc_entries)) {
            if (s.run_loaded) ++s.run;
            const std::byte* e = s.stsc.get(8 + s.run * 12, 12);
            if (e == nullptr) return fail(Mp4SampleProblem::TableTruncated);
            s.run_spc = rd32(e + 4);
            s.run_desc = rd32(e + 8);
            s.run_loaded = true;
            if (s.run + 1 < t.stsc_entries) {
                const std::byte* n = s.stsc.get(8 + (s.run + 1) * 12, 4);
                if (n == nullptr) return fail(Mp4SampleProblem::TableTruncated);
                s.next_first = rd32(n);
            } else {
                s.next_first = static_cast<uint64_t>(t.chunk_count) + 1;
            }
        }
        if (s.run_spc == 0) {   // a run of chunks without samples: skip it whole
            s.chunk = s.next_first - 1;
            continue;
        }
        s.left_in_chunk = s.run_spc;
        const uint64_t width = t.offsets_64 ? 8 : 4;
        const std::byte* o = s.stco.get(8 + (s.chunk - 1) * width, static_cast<size_t>(width));
        if (o == nullptr) return fail(Mp4SampleProblem::TableTruncated);
        s.pos_in_chunk = t.offsets_64 ? rd64(o) : rd32(o);
    }

    // the size
    uint32_t size = 0;
    if (t.size_field_bits == 0) {
        size = t.constant_size;
    } else if (t.size_field_bits == 32) {
        const std::byte* z = s.stsz.get(12 + index_ * 4, 4);
        if (z == nullptr) return fail(Mp4SampleProblem::TableTruncated);
        size = rd32(z);
    } else if (t.size_field_bits == 16) {
        const std::byte* z = s.stsz.get(12 + index_ * 2, 2);
        if (z == nullptr) return fail(Mp4SampleProblem::TableTruncated);
        size = rd16(z);
    } else if (t.size_field_bits == 8) {
        const std::byte* z = s.stsz.get(12 + index_, 1);
        if (z == nullptr) return fail(Mp4SampleProblem::TableTruncated);
        size = u8(*z);
    } else {
        const std::byte* z = s.stsz.get(12 + index_ / 2, 1);
        if (z == nullptr) return fail(Mp4SampleProblem::TableTruncated);
        size = (index_ % 2 == 0) ? (u8(*z) >> 4) : (u8(*z) & 0xF);
    }

    // the duration
    while (s.stts_left == 0) {
        if (s.stts_pos >= t.stts_entries) return fail(Mp4SampleProblem::TableUnusable);
        const std::byte* e = s.stts.get(8 + s.stts_pos * 8, 8);
        if (e == nullptr) return fail(Mp4SampleProblem::TableTruncated);
        s.stts_left = rd32(e);
        s.stts_delta = rd32(e + 4);
        ++s.stts_pos;
    }

    uint64_t end = 0;
    if (!checked_add(s.pos_in_chunk, static_cast<uint64_t>(size), end)) return fail(Mp4SampleProblem::OffsetOverflow);
    if (!range_within(s.pos_in_chunk, size, src_.size())) return fail(Mp4SampleProblem::PastFile);

    out.offset = s.pos_in_chunk;
    out.size = size;
    out.duration = s.stts_delta;
    out.chunk = static_cast<uint32_t>(s.chunk);
    out.description = s.run_desc;
    s.pos_in_chunk = end;
    --s.left_in_chunk;
    --s.stts_left;
    ++index_;
    return true;
}

uint64_t Mp4SampleCursor::rest_of_chunk(uint32_t first_size, uint64_t& samples, bool& sizes_differ) {
    samples = 0;
    if (problem_ != Mp4SampleProblem::None || !impl_ || table_.size_field_bits != 32) return 0;
    Impl& s = *impl_;
    uint64_t n = std::min(std::min<uint64_t>(s.left_in_chunk, s.stts_left), table_.sample_count - index_);
    const uint64_t rel = 12 + index_ * 4;
    n = std::min(n, s.stsz.held(rel) / 4);
    if (n == 0) return 0;
    const std::byte* z = s.stsz.get(rel, 4);
    if (z == nullptr) return 0;
    const uint64_t room = src_.size() - s.pos_in_chunk;   // next() accepted a range that ends at pos_in_chunk
    uint64_t bytes = 0, k = 0;
    bool differ = false;
    for (; k < n; ++k) {
        const uint32_t size = rd32(z + k * 4);
        if (size > room - bytes) break;
        bytes += size;
        differ |= size != first_size;
    }
    budget_.mp4_sample_ranges.add(k);
    s.pos_in_chunk += bytes;
    s.left_in_chunk -= static_cast<uint32_t>(k);
    s.stts_left -= static_cast<uint32_t>(k);
    index_ += k;
    samples = k;
    if (differ) sizes_differ = true;
    return bytes;
}

Mp4SampleList locate_samples(const ByteSource& src, const Mp4SampleTable& table, Budget& budget, uint64_t max_samples) {
    Mp4SampleList list;
    Mp4SampleCursor cursor(src, table, budget);
    list.samples.reserve(static_cast<size_t>(std::min<uint64_t>({table.sample_count, max_samples, 1u << 20})));
    Mp4Sample s;
    while (list.samples.size() < max_samples && cursor.next(s)) list.samples.push_back(s);
    list.problem = cursor.problem();
    list.complete = list.problem == Mp4SampleProblem::None && table.usable && list.samples.size() == table.sample_count;
    return list;
}

const char* mp4_sample_problem_text(Mp4SampleProblem problem) noexcept {
    switch (problem) {
        case Mp4SampleProblem::None: return "none";
        case Mp4SampleProblem::TableUnusable: return "the sample tables are inconsistent";
        case Mp4SampleProblem::TableTruncated: return "a sample table could not be read";
        case Mp4SampleProblem::OffsetOverflow: return "a sample offset overflows 64 bits";
        case Mp4SampleProblem::PastFile: return "a sample lies outside the file";
        case Mp4SampleProblem::MissingDefault: return "a sample duration or size is given neither by the run, the 'tfhd' nor the 'trex'";
        case Mp4SampleProblem::RunInconsistent: return "a track run is unusable";
    }
    return "";
}

}  // namespace ag4
