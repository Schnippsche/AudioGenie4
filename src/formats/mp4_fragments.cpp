// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/mp4_fragments.hpp"

#include "core/checked.hpp"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <utility>

namespace ag4 {
namespace {

constexpr uint32_t kMehd = mp4_type("mehd");
constexpr uint32_t kTrex = mp4_type("trex");
constexpr uint32_t kMoov = mp4_type("moov");
constexpr uint32_t kMvex = mp4_type("mvex");
constexpr uint32_t kMoof = mp4_type("moof");
constexpr uint32_t kMfhd = mp4_type("mfhd");
constexpr uint32_t kTraf = mp4_type("traf");
constexpr uint32_t kTfhd = mp4_type("tfhd");
constexpr uint32_t kTfdt = mp4_type("tfdt");
constexpr uint32_t kTrun = mp4_type("trun");
constexpr uint32_t kMdat = mp4_type("mdat");
constexpr uint32_t kSidx = mp4_type("sidx");
constexpr uint32_t kMfra = mp4_type("mfra");
constexpr uint32_t kTfra = mp4_type("tfra");
constexpr uint32_t kMfro = mp4_type("mfro");

constexpr size_t kWindow = 16384;                  // the largest read of a run
constexpr uint64_t kTfraEntriesKept = 65536;       // the entries of one `tfra` that are stored (the rest is counted in declared_entries)

constexpr uint32_t kTfhdKnownFlags = kTfhdBaseDataOffset | kTfhdSampleDescriptionIndex | kTfhdDefaultSampleDuration | kTfhdDefaultSampleSize |
                                     kTfhdDefaultSampleFlags | kTfhdDurationIsEmpty | kTfhdDefaultBaseIsMoof;
constexpr uint32_t kTrunKnownFlags = kTrunDataOffset | kTrunFirstSampleFlags | kTrunSampleDuration | kTrunSampleSize | kTrunSampleFlags |
                                     kTrunSampleCompositionOffset;

unsigned u8(std::byte b) noexcept { return static_cast<unsigned>(b); }
uint16_t rd16(const std::byte* p) noexcept { return static_cast<uint16_t>((u8(p[0]) << 8) | u8(p[1])); }
uint32_t rd32(const std::byte* p) noexcept { return (u8(p[0]) << 24) | (u8(p[1]) << 16) | (u8(p[2]) << 8) | u8(p[3]); }
uint64_t rd64(const std::byte* p) noexcept { return (static_cast<uint64_t>(rd32(p)) << 32) | rd32(p + 4); }
uint64_t rdn(const std::byte* p, unsigned n) noexcept {
    uint64_t v = 0;
    for (unsigned i = 0; i < n; ++i) v = (v << 8) | u8(p[i]);
    return v;
}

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

// false (and an issue) if the payload is shorter than `need`.
bool require_size(const Mp4Box& b, uint64_t need, const std::string& path, Mp4Issues& issues, const char* what) {
    if (b.payload.length >= need) return true;
    add_issue(issues, Severity::Warning, b.range.offset, path,
              std::string("'") + what + "' has " + std::to_string(b.payload.length) + " bytes, " + std::to_string(need) + " are needed; not read");
    return false;
}

// A range read through windows of 16 KiB; offsets are relative to the start of the range.
class Window {
public:
    Window() = default;
    Window(const ByteSource& src, ByteRange range) noexcept : src_(&src), range_(range) {}

    // `n` bytes at `rel`, valid until the next call; nullptr if they lie outside the range or the source did not deliver them.
    const std::byte* get(uint64_t rel, size_t n) {
        if (src_ == nullptr || rel > range_.length || range_.length - rel < n) return nullptr;
        const uint64_t abs = range_.offset + rel;
        if (!have_ || abs < chunk_.offset || abs + n > chunk_.end()) {
            chunk_ = read_chunk(*src_, abs, static_cast<size_t>(std::min<uint64_t>(range_.length - rel, kWindow)));
            have_ = true;
            if (chunk_.data.size() < n) return nullptr;
        }
        return chunk_.data.data() + (abs - chunk_.offset);
    }

private:
    const ByteSource* src_ = nullptr;
    ByteRange range_;
    Chunk chunk_;
    bool have_ = false;
};

// The version of a full box (the first payload byte): only 0 and `max_version` and below are defined.
bool version_of(const std::vector<std::byte>& h, const Mp4Box& box, unsigned max_version, const std::string& path, Mp4Issues& issues, const char* what,
                unsigned& version) {
    if (h.empty()) {
        add_issue(issues, Severity::Warning, box.range.offset, path, std::string("'") + what + "' is empty; not read");
        return false;
    }
    version = u8(h[0]);
    if (version > max_version) {
        add_issue(issues, Severity::Warning, box.range.offset, path,
                  std::string("'") + what + "' has version " + std::to_string(version) + ", only up to " + std::to_string(max_version) + " is defined; not read");
        return false;
    }
    return true;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------------------------
// mvex
// ---------------------------------------------------------------------------------------------------------------------------------------

const Mp4Trex* Mp4Mvex::find_trex(uint32_t track_id) const noexcept {
    for (const Mp4Trex& t : trex) {
        if (t.track_id == track_id) return &t;
    }
    return nullptr;
}

Mp4Mvex read_mvex(const ByteSource& src, const Mp4Box& mvex, const std::string& path, Mp4Issues& issues) {
    Mp4Mvex out;
    for (const Mp4Box& c : mvex.children) {
        if (c.problem != Mp4Problem::None) continue;
        if (c.type == kMehd) {
            const std::string p = path + "/mehd";
            if (out.has_mehd) {
                add_issue(issues, Severity::Warning, c.range.offset, p, "a second 'mehd'; ignored");
                continue;
            }
            const std::vector<std::byte> h = head_of(src, c, 12);
            unsigned version = 0;
            if (!version_of(h, c, 1, p, issues, "mehd", version)) continue;
            if (!require_size(c, version == 0 ? 8 : 12, p, issues, "mehd")) continue;
            out.has_mehd = true;
            out.mehd_version = static_cast<uint8_t>(version);
            out.fragment_duration = version == 0 ? rd32(h.data() + 4) : rd64(h.data() + 4);
        } else if (c.type == kTrex) {
            const std::string p = path + "/trex";
            if (!require_size(c, 24, p, issues, "trex")) continue;
            const std::vector<std::byte> h = head_of(src, c, 24);
            Mp4Trex t;
            t.track_id = rd32(h.data() + 4);
            t.default_sample_description_index = rd32(h.data() + 8);
            t.default_sample_duration = rd32(h.data() + 12);
            t.default_sample_size = rd32(h.data() + 16);
            t.default_sample_flags = rd32(h.data() + 20);
            if (t.track_id == 0) add_issue(issues, Severity::Warning, c.range.offset, p, "'trex' has the track ID 0, which is not allowed");
            if (out.find_trex(t.track_id) != nullptr) {
                add_issue(issues, Severity::Warning, c.range.offset, p, "a second 'trex' for the track " + std::to_string(t.track_id) + "; ignored");
                continue;
            }
            out.trex.push_back(t);
        }
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// moof
// ---------------------------------------------------------------------------------------------------------------------------------------

std::optional<Mp4TrackFragmentHeader> read_tfhd(const ByteSource& src, const Mp4Box& box, const std::string& path, Mp4Issues& issues) {
    if (box.problem != Mp4Problem::None) return std::nullopt;
    const std::vector<std::byte> h = head_of(src, box, 40);
    unsigned version = 0;
    if (!version_of(h, box, 0, path, issues, "tfhd", version)) return std::nullopt;
    if (!require_size(box, 8, path, issues, "tfhd")) return std::nullopt;
    Mp4TrackFragmentHeader t;
    t.flags = rd32(h.data()) & 0xFFFFFF;
    t.track_id = rd32(h.data() + 4);
    uint64_t need = 8;
    if ((t.flags & kTfhdBaseDataOffset) != 0) need += 8;
    if ((t.flags & kTfhdSampleDescriptionIndex) != 0) need += 4;
    if ((t.flags & kTfhdDefaultSampleDuration) != 0) need += 4;
    if ((t.flags & kTfhdDefaultSampleSize) != 0) need += 4;
    if ((t.flags & kTfhdDefaultSampleFlags) != 0) need += 4;
    if (!require_size(box, need, path, issues, "tfhd")) return std::nullopt;
    const std::byte* p = h.data() + 8;
    if ((t.flags & kTfhdBaseDataOffset) != 0) {
        t.base_data_offset = rd64(p);
        p += 8;
    }
    if ((t.flags & kTfhdSampleDescriptionIndex) != 0) {
        t.sample_description_index = rd32(p);
        p += 4;
    }
    if ((t.flags & kTfhdDefaultSampleDuration) != 0) {
        t.default_sample_duration = rd32(p);
        p += 4;
    }
    if ((t.flags & kTfhdDefaultSampleSize) != 0) {
        t.default_sample_size = rd32(p);
        p += 4;
    }
    if ((t.flags & kTfhdDefaultSampleFlags) != 0) t.default_sample_flags = rd32(p);
    t.duration_is_empty = (t.flags & kTfhdDurationIsEmpty) != 0;
    t.default_base_is_moof = (t.flags & kTfhdDefaultBaseIsMoof) != 0;
    if (t.track_id == 0) add_issue(issues, Severity::Warning, box.range.offset, path, "'tfhd' has the track ID 0, which is not allowed");
    if ((t.flags & kTfhdBaseDataOffset) != 0 && t.default_base_is_moof) {
        add_issue(issues, Severity::Info, box.range.offset, path, "'tfhd' has both base-data-offset-present and default-base-is-moof; the explicit base data offset is used");
    }
    if ((t.flags & ~kTfhdKnownFlags) != 0) {
        add_issue(issues, Severity::Info, box.range.offset, path, "'tfhd' has the undefined flags " + hex32(t.flags & ~kTfhdKnownFlags));
    }
    return t;
}

std::optional<uint64_t> read_tfdt(const ByteSource& src, const Mp4Box& box, const std::string& path, Mp4Issues& issues) {
    if (box.problem != Mp4Problem::None) return std::nullopt;
    const std::vector<std::byte> h = head_of(src, box, 12);
    unsigned version = 0;
    if (!version_of(h, box, 1, path, issues, "tfdt", version)) return std::nullopt;
    if (!require_size(box, version == 0 ? 8 : 12, path, issues, "tfdt")) return std::nullopt;
    return version == 0 ? rd32(h.data() + 4) : rd64(h.data() + 4);
}

Mp4TrackRun read_trun(const ByteSource& src, const Mp4Box& box, const std::string& path, Mp4Issues& issues) {
    Mp4TrackRun r;
    r.range = box.range;
    if (box.problem != Mp4Problem::None) return r;
    const std::vector<std::byte> h = head_of(src, box, 16);
    unsigned version = 0;
    if (!version_of(h, box, 1, path, issues, "trun", version)) return r;
    if (!require_size(box, 8, path, issues, "trun")) return r;
    r.version = static_cast<uint8_t>(version);
    r.flags = rd32(h.data()) & 0xFFFFFF;
    r.sample_count = rd32(h.data() + 4);
    uint64_t header = 8;
    if ((r.flags & kTrunDataOffset) != 0) header += 4;
    if ((r.flags & kTrunFirstSampleFlags) != 0) header += 4;
    if (!require_size(box, header, path, issues, "trun")) return r;
    const std::byte* p = h.data() + 8;
    if ((r.flags & kTrunDataOffset) != 0) {
        r.data_offset = static_cast<int32_t>(rd32(p));
        p += 4;
    }
    if ((r.flags & kTrunFirstSampleFlags) != 0) r.first_sample_flags = rd32(p);
    unsigned fields = 0;
    for (uint32_t f : {kTrunSampleDuration, kTrunSampleSize, kTrunSampleFlags, kTrunSampleCompositionOffset}) {
        if ((r.flags & f) != 0) ++fields;
    }
    r.entry_size = 4 * fields;
    r.entries = ByteRange{box.payload.offset + header, box.payload.length - header};
    if ((r.flags & ~kTrunKnownFlags) != 0) {
        add_issue(issues, Severity::Info, box.range.offset, path, "'trun' has the undefined flags " + hex32(r.flags & ~kTrunKnownFlags));
    }
    if ((r.flags & kTrunFirstSampleFlags) != 0 && (r.flags & kTrunSampleFlags) != 0) {
        add_issue(issues, Severity::Info, box.range.offset, path, "'trun' has both first-sample-flags and per-sample flags; the first sample takes the first-sample-flags");
    }
    uint64_t need = 0;
    if (!checked_mul<uint64_t>(r.sample_count, r.entry_size, need) || need > r.entries.length) {
        add_issue(issues, Severity::Warning, box.range.offset, path,
                  "'trun' declares " + std::to_string(r.sample_count) + " samples of " + std::to_string(r.entry_size) + " bytes but holds " +
                      std::to_string(r.entries.length) + " bytes of sample data; not used");
        return r;
    }
    if (r.entries.length > need) {
        add_issue(issues, Severity::Info, box.range.offset, path, "'trun' has " + std::to_string(r.entries.length - need) + " bytes behind its samples");
        r.entries.length = need;
    }
    r.usable = true;
    return r;
}

namespace {

Mp4TrackFragment read_traf(const ByteSource& src, const Mp4Box& traf, const std::string& path, Mp4Issues& issues) {
    Mp4TrackFragment t;
    t.range = traf.range;
    bool seen_tfhd = false, seen_tfdt = false;
    bool run_before_header = false;
    for (const Mp4Box& c : traf.children) {
        if (c.problem != Mp4Problem::None) continue;
        if (c.type == kTfhd) {
            if (seen_tfhd) {
                add_issue(issues, Severity::Warning, c.range.offset, path + "/tfhd", "a second 'tfhd'; ignored");
                continue;
            }
            seen_tfhd = true;
            t.header = read_tfhd(src, c, path + "/tfhd", issues);
        } else if (c.type == kTfdt) {
            if (seen_tfdt) {
                add_issue(issues, Severity::Warning, c.range.offset, path + "/tfdt", "a second 'tfdt'; ignored");
                continue;
            }
            seen_tfdt = true;
            t.base_media_decode_time = read_tfdt(src, c, path + "/tfdt", issues);
        } else if (c.type == kTrun) {
            if (!seen_tfhd) run_before_header = true;
            t.runs.push_back(read_trun(src, c, path + "/trun", issues));
        }
    }
    if (!t.header) {
        add_issue(issues, Severity::Warning, traf.range.offset, path, seen_tfhd ? "'traf' without a usable 'tfhd'; its samples belong to no track" : "'traf' without 'tfhd'; its samples belong to no track");
    } else if (run_before_header) {
        add_issue(issues, Severity::Info, traf.range.offset, path, "'trun' in front of 'tfhd'");
    }
    if (t.header && t.header->duration_is_empty) {
        for (const Mp4TrackRun& r : t.runs) {
            if (r.sample_count != 0) {
                add_issue(issues, Severity::Warning, r.range.offset, path + "/trun", "'trun' with samples in a 'traf' whose 'tfhd' says duration-is-empty");
                break;
            }
        }
    }
    return t;
}

}  // namespace

Mp4MovieFragment read_moof(const ByteSource& src, const Mp4Box& moof, const std::string& path, Mp4Issues& issues) {
    Mp4MovieFragment m;
    m.range = moof.range;
    bool seen_mfhd = false;
    for (const Mp4Box& c : moof.children) {
        if (c.problem != Mp4Problem::None) continue;
        if (c.type == kMfhd) {
            const std::string p = path + "/mfhd";
            if (seen_mfhd) {
                add_issue(issues, Severity::Warning, c.range.offset, p, "a second 'mfhd'; ignored");
                continue;
            }
            seen_mfhd = true;
            if (!require_size(c, 8, p, issues, "mfhd")) continue;
            const std::vector<std::byte> h = head_of(src, c, 8);
            m.has_mfhd = true;
            m.sequence_number = rd32(h.data() + 4);
        } else if (c.type == kTraf) {
            m.trafs.push_back(read_traf(src, c, path + "/traf", issues));
        }
    }
    if (!m.has_mfhd) add_issue(issues, Severity::Warning, moof.range.offset, path, "'moof' without a usable 'mfhd'");
    if (m.trafs.empty()) add_issue(issues, Severity::Info, moof.range.offset, path, "'moof' without 'traf'");
    return m;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// sidx
// ---------------------------------------------------------------------------------------------------------------------------------------

std::optional<Mp4Sidx> read_sidx(const ByteSource& src, const Mp4Box& box, const std::string& path, Mp4Issues& issues) {
    if (box.problem != Mp4Problem::None) return std::nullopt;
    const std::vector<std::byte> h = head_of(src, box, 32);
    unsigned version = 0;
    if (!version_of(h, box, 1, path, issues, "sidx", version)) return std::nullopt;
    const uint64_t fixed = version == 0 ? 24 : 32;
    if (!require_size(box, fixed, path, issues, "sidx")) return std::nullopt;
    Mp4Sidx s;
    s.range = box.range;
    s.version = static_cast<uint8_t>(version);
    s.reference_id = rd32(h.data() + 4);
    s.timescale = rd32(h.data() + 8);
    const std::byte* p = h.data() + 12;
    if (version == 0) {
        s.earliest_presentation_time = rd32(p);
        s.first_offset = rd32(p + 4);
        p += 8;
    } else {
        s.earliest_presentation_time = rd64(p);
        s.first_offset = rd64(p + 8);
        p += 16;
    }
    s.declared_references = rd16(p + 2);
    s.anchor = box.range.offset + box.range.length;   // the walk clamps `range` to the file, so this does not overflow
    const uint64_t room = (box.payload.length - fixed) / 12;
    const uint64_t n = std::min<uint64_t>(s.declared_references, room);
    if (n < s.declared_references) {
        add_issue(issues, Severity::Warning, box.range.offset, path, "'sidx' declares " + std::to_string(s.declared_references) + " references but the box holds " + std::to_string(room));
    } else if (box.payload.length - fixed > n * 12) {
        add_issue(issues, Severity::Info, box.range.offset, path, "'sidx' has " + std::to_string(box.payload.length - fixed - n * 12) + " bytes behind its references");
    }
    const Chunk c = read_chunk(src, box.payload.offset + fixed, static_cast<size_t>(n * 12));
    const size_t have = c.data.size() / 12;
    auto running = checked<uint64_t>(s.anchor) + s.first_offset;
    for (size_t i = 0; i < have; ++i) {
        const std::byte* q = c.data.data() + i * 12;
        Mp4SidxReference r;
        const uint32_t a = rd32(q);
        r.points_to_sidx = (a >> 31) != 0;
        r.referenced_size = a & 0x7FFFFFFF;
        r.subsegment_duration = rd32(q + 4);
        const uint32_t b = rd32(q + 8);
        r.starts_with_sap = (b >> 31) != 0;
        r.sap_type = static_cast<uint8_t>((b >> 28) & 7);
        r.sap_delta_time = b & 0x0FFFFFFF;
        r.offset_ok = running.try_get(r.offset);
        running = running + r.referenced_size;
        s.references.push_back(r);
    }
    return s;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// mfra
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

std::optional<Mp4Tfra> read_tfra(const ByteSource& src, const Mp4Box& box, const std::string& path, Mp4Issues& issues, Budget& budget) {
    if (box.problem != Mp4Problem::None) return std::nullopt;
    const std::vector<std::byte> h = head_of(src, box, 16);
    unsigned version = 0;
    if (!version_of(h, box, 1, path, issues, "tfra", version)) return std::nullopt;
    if (!require_size(box, 16, path, issues, "tfra")) return std::nullopt;
    Mp4Tfra t;
    t.version = static_cast<uint8_t>(version);
    t.track_id = rd32(h.data() + 4);
    const uint32_t sizes = rd32(h.data() + 8);
    t.length_size_of_traf_num = static_cast<uint8_t>((sizes >> 4) & 3);
    t.length_size_of_trun_num = static_cast<uint8_t>((sizes >> 2) & 3);
    t.length_size_of_sample_num = static_cast<uint8_t>(sizes & 3);
    t.declared_entries = rd32(h.data() + 12);
    if ((sizes >> 6) != 0) add_issue(issues, Severity::Info, box.range.offset, path, "'tfra' has reserved bits set (" + hex32(sizes >> 6) + ")");
    const unsigned nt = t.length_size_of_traf_num + 1u, nr = t.length_size_of_trun_num + 1u, ns = t.length_size_of_sample_num + 1u;
    const unsigned wide = version == 0 ? 4 : 8;
    const uint64_t entry_size = 2ull * wide + nt + nr + ns;
    const uint64_t room = (box.payload.length - 16) / entry_size;
    uint64_t n = std::min<uint64_t>(t.declared_entries, room);
    if (n < t.declared_entries) {
        add_issue(issues, Severity::Warning, box.range.offset, path, "'tfra' declares " + std::to_string(t.declared_entries) + " entries but the box holds " + std::to_string(room));
    } else if (box.payload.length - 16 > n * entry_size) {
        add_issue(issues, Severity::Info, box.range.offset, path, "'tfra' has " + std::to_string(box.payload.length - 16 - n * entry_size) + " bytes behind its entries");
    }
    if (n > kTfraEntriesKept) {
        add_issue(issues, Severity::Info, box.range.offset, path, "'tfra' has " + std::to_string(n) + " entries; the first " + std::to_string(kTfraEntriesKept) + " are kept");
        n = kTfraEntriesKept;
    }
    budget.mp4_sample_ranges.add(n);
    budget.memory.add(memory_bytes<Mp4TfraEntry>(n));
    const Chunk c = read_chunk(src, box.payload.offset + 16, static_cast<size_t>(n * entry_size));
    const size_t have = c.data.size() / static_cast<size_t>(entry_size);
    t.entries.reserve(have);
    for (size_t i = 0; i < have; ++i) {
        const std::byte* q = c.data.data() + i * entry_size;
        Mp4TfraEntry e;
        e.time = rdn(q, wide);
        e.moof_offset = rdn(q + wide, wide);
        q += 2 * wide;
        e.traf_number = static_cast<uint32_t>(rdn(q, nt));
        e.trun_number = static_cast<uint32_t>(rdn(q + nt, nr));
        e.sample_number = static_cast<uint32_t>(rdn(q + nt + nr, ns));
        t.entries.push_back(e);
    }
    return t;
}

}  // namespace

Mp4Mfra read_mfra(const ByteSource& src, const Mp4Box& mfra, const std::string& path, Mp4Issues& issues, Budget& budget) {
    Mp4Mfra m;
    m.range = mfra.range;
    for (const Mp4Box& c : mfra.children) {
        if (c.problem != Mp4Problem::None) continue;
        if (c.type == kTfra) {
            if (std::optional<Mp4Tfra> t = read_tfra(src, c, path + "/tfra", issues, budget)) m.tfra.push_back(std::move(*t));
        } else if (c.type == kMfro) {
            if (m.has_mfro) {
                add_issue(issues, Severity::Warning, c.range.offset, path + "/mfro", "a second 'mfro'; ignored");
                continue;
            }
            if (!require_size(c, 8, path + "/mfro", issues, "mfro")) continue;
            const std::vector<std::byte> h = head_of(src, c, 8);
            m.has_mfro = true;
            m.mfro_size = rd32(h.data() + 4);
        }
    }
    if (!m.has_mfro) {
        add_issue(issues, Severity::Warning, mfra.range.offset, path, "'mfra' without a usable 'mfro'");
    } else {
        const bool last = !mfra.children.empty() && mfra.children.back().type == kMfro;
        const bool ends_file = mfra.range.offset + mfra.range.length == src.size();
        m.mfro_consistent = last && m.mfro_size == mfra.range.length && ends_file;
        if (!m.mfro_consistent) {
            add_issue(issues, Severity::Warning, mfra.range.offset, path,
                      "'mfro' is inconsistent: its size is " + std::to_string(m.mfro_size) + ", the 'mfra' has " + std::to_string(mfra.range.length) + " bytes" +
                          (last ? "" : ", 'mfro' is not the last child") + (ends_file ? "" : ", the 'mfra' does not end the file"));
        }
    }
    return m;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// All fragments
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

uint64_t moof_memory(const Mp4MovieFragment& m) {
    uint64_t n = memory_bytes<Mp4MovieFragment>();
    for (const Mp4TrackFragment& t : m.trafs) n += memory_bytes<Mp4TrackFragment>() + memory_bytes<Mp4TrackRun>(t.runs.size());
    return n;
}

}  // namespace

Mp4Fragments read_fragments(const ByteSource& src, const std::vector<Mp4Box>& top_level, const std::vector<uint32_t>& movie_track_ids, Budget& budget) {
    Mp4Fragments f;
    // What a box adds is charged to budget.memory once it is read (it is bounded by its boxes, which the walk charged); the tfra entries are
    // charged by read_tfra.  The issues are charged as they come, from `charged` on.
    size_t charged = 0;
    const auto charge_issues = [&] {
        budget.memory.add(mp4_issues_memory(f.issues, charged));
        charged = f.issues.size();
    };
    bool seen_moov = false;
    for (const Mp4Box& b : top_level) {
        if (b.type == kMdat) {
            budget.memory.add(memory_bytes<ByteRange>());
            f.mdats.push_back(b.payload);
            continue;
        }
        if (b.problem != Mp4Problem::None) continue;
        if (b.type == kMoov && !seen_moov) {
            seen_moov = true;
            if (const Mp4Box* mvex = find_box(b.children, kMvex)) {
                f.fragmented = true;
                f.mvex = read_mvex(src, *mvex, "moov/mvex", f.issues);
                budget.memory.add(memory_bytes<Mp4Mvex>() + memory_bytes<Mp4Trex>(f.mvex->trex.size()));
            }
        } else if (b.type == kMoof) {
            f.moofs.push_back(read_moof(src, b, "moof", f.issues));
            budget.memory.add(moof_memory(f.moofs.back()));
        } else if (b.type == kSidx) {
            if (std::optional<Mp4Sidx> s = read_sidx(src, b, "sidx", f.issues)) {
                budget.memory.add(memory_bytes<Mp4Sidx>() + memory_bytes<Mp4SidxReference>(s->references.size()));
                f.sidx.push_back(std::move(*s));
            }
        } else if (b.type == kMfra) {
            if (f.mfra) {
                add_issue(f.issues, Severity::Warning, b.range.offset, "mfra", "a second 'mfra'; ignored");
            } else {
                f.mfra = read_mfra(src, b, "mfra", f.issues, budget);
                budget.memory.add(memory_bytes<Mp4Tfra>(f.mfra->tfra.size()));
            }
        }
        charge_issues();
    }

    if (!f.moofs.empty() && !f.mvex) {
        add_issue(f.issues, Severity::Warning, f.moofs.front().range.offset, "moof", "'moof' in a file whose 'moov' has no 'mvex'");
    }
    charge_issues();
    uint32_t previous_sequence = 0;
    bool have_previous = false;
    std::vector<uint32_t> reported_unknown, reported_no_trex;
    for (const Mp4MovieFragment& m : f.moofs) {
        const size_t reported_before = reported_unknown.size() + reported_no_trex.size();
        if (m.has_mfhd) {
            if (have_previous && m.sequence_number <= previous_sequence) {
                add_issue(f.issues, Severity::Info, m.range.offset, "moof/mfhd",
                          "sequence number " + std::to_string(m.sequence_number) + " does not follow " + std::to_string(previous_sequence));
            }
            previous_sequence = m.sequence_number;
            have_previous = true;
        }
        for (const Mp4TrackFragment& t : m.trafs) {
            if (!t.header) continue;
            const uint32_t id = t.header->track_id;
            if ((t.header->flags & (kTfhdBaseDataOffset | kTfhdDefaultBaseIsMoof)) == 0) f.uses_implicit_base = true;
            if (!movie_track_ids.empty() && std::find(movie_track_ids.begin(), movie_track_ids.end(), id) == movie_track_ids.end() &&
                std::find(reported_unknown.begin(), reported_unknown.end(), id) == reported_unknown.end()) {
                reported_unknown.push_back(id);
                add_issue(f.issues, Severity::Warning, t.range.offset, "moof/traf", "'traf' for the track " + std::to_string(id) + ", which the movie does not have");
            }
            if (f.mvex && f.mvex->find_trex(id) == nullptr && std::find(reported_no_trex.begin(), reported_no_trex.end(), id) == reported_no_trex.end()) {
                reported_no_trex.push_back(id);
                add_issue(f.issues, Severity::Warning, t.range.offset, "moof/traf", "no 'trex' for the track " + std::to_string(id) + " in 'mvex'");
            }
        }
        budget.memory.add(memory_bytes<uint32_t>(reported_unknown.size() + reported_no_trex.size() - reported_before));
        charge_issues();
    }
    if (f.mfra) {
        // The offsets of the moofs, sorted once (charged to the memory budget): one binary search per entry.
        budget.memory.add(memory_bytes<uint64_t>(f.moofs.size()));
        std::vector<uint64_t> moof_offsets;
        moof_offsets.reserve(f.moofs.size());
        for (const Mp4MovieFragment& m : f.moofs) moof_offsets.push_back(m.range.offset);
        std::sort(moof_offsets.begin(), moof_offsets.end());
        for (const Mp4Tfra& t : f.mfra->tfra) {
            for (const Mp4TfraEntry& e : t.entries) {
                const bool hit = std::binary_search(moof_offsets.begin(), moof_offsets.end(), e.moof_offset);
                if (!hit) {
                    add_issue(f.issues, Severity::Warning, f.mfra->range.offset, "mfra/tfra",
                              "an entry of the track " + std::to_string(t.track_id) + " points at " + std::to_string(e.moof_offset) + ", where no 'moof' starts");
                    break;
                }
            }
        }
    }
    charge_issues();
    return f;
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Locating the samples
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

constexpr unsigned kNoField = ~0u;

// Where the per-sample fields lie in an entry of a run.
struct Layout {
    unsigned duration = kNoField, size = kNoField, flags = kNoField, cto = kNoField;
};
Layout layout_of(uint32_t trun_flags) {
    Layout l;
    unsigned at = 0;
    if ((trun_flags & kTrunSampleDuration) != 0) {
        l.duration = at;
        at += 4;
    }
    if ((trun_flags & kTrunSampleSize) != 0) {
        l.size = at;
        at += 4;
    }
    if ((trun_flags & kTrunSampleFlags) != 0) {
        l.flags = at;
        at += 4;
    }
    if ((trun_flags & kTrunSampleCompositionOffset) != 0) l.cto = at;
    return l;
}

// base + signed offset, 64-bit checked.
bool add_signed(uint64_t base, int64_t delta, uint64_t& out) {
    if (delta >= 0) return checked_add(base, static_cast<uint64_t>(delta), out);
    return checked_sub(base, static_cast<uint64_t>(-delta), out);
}

}  // namespace

class Mp4FragmentCursor::Impl {
public:
    // the position of the next run to consider
    size_t fi = 0, ti = 0, ri = 0;
    bool moof_entered = false;
    bool in_traf = false;
    // the base data offset of the current traf and the ends of the data
    uint64_t base = 0;
    bool base_known = true;
    uint64_t traf_end = 0;           // behind the previous run of this traf (the base before the first)
    bool traf_end_known = true;
    uint64_t prev_end = 0;           // behind the previous run in file order (the implicit base)
    bool prev_end_known = true;
    // the active run of the track
    bool run_active = false;
    const Mp4TrackRun* run = nullptr;
    Window entries;
    Layout layout;
    uint64_t pos = 0;
    uint32_t k = 0;
    uint32_t moof_number = 0;
    uint32_t traf_index = 0, run_index = 0;
    std::optional<uint32_t> default_duration, default_size, default_flags;
    uint32_t description = 0;
};

Mp4FragmentCursor::Mp4FragmentCursor(const ByteSource& src, const Mp4Fragments& fragments, uint32_t track_id, Budget& budget)
    : src_(src), fragments_(fragments), track_id_(track_id), budget_(budget), impl_(std::make_unique<Impl>()) {}

Mp4FragmentCursor::~Mp4FragmentCursor() = default;

bool Mp4FragmentCursor::next(Mp4Sample& out) {
    if (problem_ != Mp4SampleProblem::None) return false;
    Impl& s = *impl_;
    const std::vector<Mp4MovieFragment>& moofs = fragments_.moofs;
    auto fail = [&](Mp4SampleProblem p) {
        problem_ = p;
        return false;
    };

    for (;;) {
        // ---- find the next run of the track (and keep the ends of the other runs when the implicit rule needs them)
        while (!s.run_active) {
            if (s.fi >= moofs.size()) return false;
            const Mp4MovieFragment& moof = moofs[s.fi];
            if (!s.moof_entered) {
                s.moof_entered = true;
                s.ti = 0;
                s.ri = 0;
                s.in_traf = false;
                s.prev_end = moof.range.offset;   // the implicit base restarts at every moof
                s.prev_end_known = true;
            }
            if (s.ti >= moof.trafs.size()) {
                ++s.fi;
                s.moof_entered = false;
                continue;
            }
            const Mp4TrackFragment& traf = moof.trafs[s.ti];
            const bool selected = traf.header && traf.header->track_id == track_id_;
            if (!selected && !fragments_.uses_implicit_base) {   // nothing needs the ends of other tracks' runs
                ++s.ti;
                s.ri = 0;
                s.in_traf = false;
                continue;
            }
            if (!s.in_traf) {
                s.in_traf = true;
                if (!traf.header) {
                    s.base_known = false;
                    s.base = 0;
                } else if (traf.header->base_data_offset) {
                    s.base = *traf.header->base_data_offset;
                    s.base_known = true;
                } else if (traf.header->default_base_is_moof) {
                    s.base = moof.range.offset;
                    s.base_known = true;
                } else {
                    s.base = s.prev_end;
                    s.base_known = s.prev_end_known;
                }
                s.traf_end = s.base;
                s.traf_end_known = s.base_known;
            }
            if (s.ri >= traf.runs.size()) {
                ++s.ti;
                s.ri = 0;
                s.in_traf = false;
                continue;
            }
            const Mp4TrackRun& run = traf.runs[s.ri];
            const uint32_t run_index = static_cast<uint32_t>(s.ri);
            ++s.ri;

            // where the data of the run start
            bool start_known = false, start_overflow = false;
            uint64_t start = 0;
            if (run.data_offset) {
                if (s.base_known) {
                    start_known = true;
                    if (!add_signed(s.base, *run.data_offset, start)) {
                        start_known = false;
                        start_overflow = true;
                    }
                }
            } else if (s.traf_end_known) {
                start = s.traf_end;
                start_known = true;
            }

            if (!selected) {
                // only the end of the data is needed; anything unclear makes the following implicit bases unknown
                bool end_known = false;
                uint64_t end = 0;
                if (run.usable && start_known && traf.header) {   // (a traf without tfhd has no known base, so start_known is false)
                    const Mp4Trex* trex = fragments_.mvex ? fragments_.mvex->find_trex(traf.header->track_id) : nullptr;
                    uint64_t total = 0;
                    bool ok = true;
                    if (run.sample_count != 0) {
                        budget_.mp4_sample_ranges.add(run.sample_count);
                        const Layout l = layout_of(run.flags);
                        if (l.size != kNoField) {
                            Window w(src_, run.entries);
                            for (uint32_t i = 0; i < run.sample_count && ok; ++i) {
                                const std::byte* e = w.get(static_cast<uint64_t>(i) * run.entry_size + l.size, 4);
                                if (e == nullptr || !checked_add<uint64_t>(total, rd32(e), total)) ok = false;
                            }
                        } else {
                            std::optional<uint32_t> d = traf.header->default_sample_size;
                            if (!d && trex) d = trex->default_sample_size;
                            if (!d) ok = false;
                            else ok = checked_mul<uint64_t>(run.sample_count, *d, total);
                        }
                    }
                    if (ok && checked_add(start, total, end)) end_known = true;
                }
                s.prev_end_known = s.traf_end_known = end_known;
                if (end_known) s.prev_end = s.traf_end = end;
                continue;
            }

            // a run of the track
            if (!run.usable) return fail(Mp4SampleProblem::RunInconsistent);
            if (start_overflow) return fail(Mp4SampleProblem::OffsetOverflow);
            if (!start_known) return fail(Mp4SampleProblem::RunInconsistent);
            const Mp4Trex* trex = fragments_.mvex ? fragments_.mvex->find_trex(track_id_) : nullptr;
            s.layout = layout_of(run.flags);
            s.default_duration = traf.header->default_sample_duration;
            if (!s.default_duration && trex) s.default_duration = trex->default_sample_duration;
            s.default_size = traf.header->default_sample_size;
            if (!s.default_size && trex) s.default_size = trex->default_sample_size;
            s.default_flags = traf.header->default_sample_flags;
            if (!s.default_flags && trex) s.default_flags = trex->default_sample_flags;
            s.description = traf.header->sample_description_index ? *traf.header->sample_description_index : (trex ? trex->default_sample_description_index : 0);
            if (run.sample_count != 0 && ((s.layout.duration == kNoField && !s.default_duration) || (s.layout.size == kNoField && !s.default_size))) {
                return fail(Mp4SampleProblem::MissingDefault);
            }
            s.run = &run;
            s.entries = Window(src_, run.entries);
            s.pos = start;
            s.k = 0;
            s.moof_number = static_cast<uint32_t>(s.fi + 1);
            s.traf_index = static_cast<uint32_t>(s.ti);
            s.run_index = run_index;
            s.run_active = true;
        }

        // ---- the next sample of the run
        const Mp4TrackRun& run = *s.run;
        if (s.k >= run.sample_count) {   // the run is done: its end is the base of what follows
            s.traf_end = s.prev_end = s.pos;
            s.traf_end_known = s.prev_end_known = true;
            s.run_active = false;
            continue;
        }
        budget_.mp4_sample_ranges.add(1);
        const std::byte* e = nullptr;
        if (run.entry_size != 0) {
            e = s.entries.get(static_cast<uint64_t>(s.k) * run.entry_size, run.entry_size);
            if (e == nullptr) return fail(Mp4SampleProblem::TableTruncated);
        }
        const uint32_t duration = s.layout.duration != kNoField ? rd32(e + s.layout.duration) : *s.default_duration;
        const uint32_t size = s.layout.size != kNoField ? rd32(e + s.layout.size) : *s.default_size;
        Mp4FragmentSampleInfo info;
        info.run_index = s.run_index;
        info.traf_index = s.traf_index;
        info.first_in_run = s.k == 0;
        if (s.k == 0 && run.first_sample_flags) {
            info.sample_flags = *run.first_sample_flags;
            info.sample_flags_known = true;
        } else if (s.layout.flags != kNoField) {
            info.sample_flags = rd32(e + s.layout.flags);
            info.sample_flags_known = true;
        } else if (s.default_flags) {
            info.sample_flags = *s.default_flags;
            info.sample_flags_known = true;
        }
        if (s.layout.cto != kNoField) {
            const uint32_t raw = rd32(e + s.layout.cto);
            info.composition_offset = run.version == 0 ? static_cast<int64_t>(raw) : static_cast<int64_t>(static_cast<int32_t>(raw));
        }

        uint64_t end = 0;
        if (!checked_add(s.pos, static_cast<uint64_t>(size), end)) return fail(Mp4SampleProblem::OffsetOverflow);
        // Decision 17 (owner, 2026-10-15): a sample inside the file but outside every mdat counts, as in the sample tables (the reader warns)
        if (size != 0 && !range_within(s.pos, size, src_.size())) return fail(Mp4SampleProblem::PastFile);

        out.offset = s.pos;
        out.size = size;
        out.duration = duration;
        out.chunk = s.moof_number;
        out.description = s.description;
        info_ = info;
        s.pos = end;
        ++s.k;
        ++index_;
        return true;
    }
}

Mp4SampleList locate_fragment_samples(const ByteSource& src, const Mp4Fragments& fragments, uint32_t track_id, Budget& budget, uint64_t max_samples) {
    Mp4SampleList list;
    Mp4FragmentCursor cursor(src, fragments, track_id, budget);
    list.samples.reserve(static_cast<size_t>(std::min<uint64_t>(max_samples, 4096)));
    Mp4Sample s;
    while (list.samples.size() < max_samples && cursor.next(s)) list.samples.push_back(s);
    if (cursor.problem() == Mp4SampleProblem::None && list.samples.size() == max_samples && cursor.next(s)) {
        list.problem = Mp4SampleProblem::None;
        list.complete = false;   // cut
        return list;
    }
    list.problem = cursor.problem();
    list.complete = list.problem == Mp4SampleProblem::None;
    return list;
}

}  // namespace ag4
