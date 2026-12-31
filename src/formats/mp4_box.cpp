// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/mp4_box.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"

#include <algorithm>
#include <cstdio>
#include <string>
#include <string_view>

namespace ag4 {
namespace {

constexpr uint32_t kUuid = mp4_type("uuid");
constexpr uint32_t kFtyp = mp4_type("ftyp");
constexpr uint32_t kHdlr = mp4_type("hdlr");
constexpr uint32_t kMdia = mp4_type("mdia");
constexpr uint32_t kMeta = mp4_type("meta");
constexpr uint32_t kStsd = mp4_type("stsd");
constexpr uint32_t kDref = mp4_type("dref");
constexpr uint32_t kIlst = mp4_type("ilst");
constexpr uint32_t kTref = mp4_type("tref");
constexpr uint32_t kFree = mp4_type("free");
constexpr uint32_t kSkip = mp4_type("skip");
constexpr uint32_t kSoun = mp4_type("soun");

constexpr size_t kWindow = 4096;                 // the largest read of a header
constexpr uint64_t kAudioEntryFixed = 28;        // the AudioSampleEntry behind the box header: 6 reserved, index, 8 version/reserved, channels, size, 4, rate
constexpr uint64_t kQuickTimeV1Fixed = 28 + 16;  // QuickTime sound description version 1 adds four u32
constexpr uint64_t kQuickTimeV2Fixed = 64;       // QuickTime version 2 without extensions: sizeOfStructOnly = 72 = this and the 8 header bytes
constexpr uint64_t kBoxMin = 8;

unsigned u8(std::byte b) noexcept { return static_cast<unsigned>(b); }

uint32_t be32(const std::byte* p) noexcept { return (u8(p[0]) << 24) | (u8(p[1]) << 16) | (u8(p[2]) << 8) | u8(p[3]); }
uint16_t be16(const std::byte* p) noexcept { return static_cast<uint16_t>((u8(p[0]) << 8) | u8(p[1])); }
uint64_t be64(const std::byte* p) noexcept { return (static_cast<uint64_t>(be32(p)) << 32) | be32(p + 4); }

// Header bytes of the walk, read in windows so that a container of many small boxes costs few reads.
class Window {
public:
    Window(const ByteSource& src, uint64_t end) noexcept : src_(src), end_(end) {}

    // `n` bytes at `pos` (pos + n <= end), valid until the next call; nullptr if they are not there.
    const std::byte* get(uint64_t pos, size_t n) {
        if (pos > end_ || end_ - pos < n) return nullptr;
        if (pos < chunk_.offset || pos + n > chunk_.end()) {
            chunk_ = read_chunk(src_, pos, static_cast<size_t>(std::min<uint64_t>(end_ - pos, kWindow)));
            if (chunk_.data.size() < n) return nullptr;
        }
        return chunk_.data.data() + (pos - chunk_.offset);
    }

private:
    const ByteSource& src_;
    uint64_t end_;
    Chunk chunk_;
};

bool is_plain_container(uint32_t t) noexcept {
    switch (t) {
        case mp4_type("moov"): case mp4_type("trak"): case mp4_type("mdia"): case mp4_type("minf"): case mp4_type("dinf"):
        case mp4_type("stbl"): case mp4_type("edts"): case mp4_type("tref"): case mp4_type("mvex"): case mp4_type("moof"):
        case mp4_type("traf"): case mp4_type("mfra"): case mp4_type("udta"): case mp4_type("ilst"): case mp4_type("wave"):
        case mp4_type("sinf"): case mp4_type("schi"): case mp4_type("meco"):
            return true;
        default:
            return false;
    }
}

// Leaves whose layout the units of M2.6c read or that the digest names (free space included).  A `(c)` item (byte 0xA9) of the user data counts too.
bool is_known_leaf(uint32_t t) noexcept {
    if ((t >> 24) == 0xA9 || t == 0) return true;   // t == 0: the terminator atom of the sound description extensions
    switch (t) {
        case mp4_type("ftyp"): case mp4_type("styp"): case mp4_type("mdat"): case mp4_type("free"): case mp4_type("skip"): case mp4_type("wide"):
        case mp4_type("pnot"): case mp4_type("mvhd"): case mp4_type("tkhd"): case mp4_type("mdhd"): case mp4_type("hdlr"): case mp4_type("elng"):
        case mp4_type("smhd"): case mp4_type("vmhd"): case mp4_type("nmhd"): case mp4_type("gmhd"): case mp4_type("url "): case mp4_type("urn "):
        case mp4_type("alis"): case mp4_type("stts"): case mp4_type("ctts"): case mp4_type("cslg"): case mp4_type("stss"): case mp4_type("stps"):
        case mp4_type("stsc"): case mp4_type("stsz"): case mp4_type("stz2"): case mp4_type("stco"): case mp4_type("co64"): case mp4_type("sdtp"):
        case mp4_type("stsh"): case mp4_type("sgpd"): case mp4_type("sbgp"): case mp4_type("elst"): case mp4_type("frma"): case mp4_type("esds"):
        case mp4_type("chan"): case mp4_type("schm"): case mp4_type("dac3"): case mp4_type("dec3"): case mp4_type("dOps"): case mp4_type("dfLa"):
        case mp4_type("btrt"): case mp4_type("mehd"): case mp4_type("trex"): case mp4_type("mfhd"): case mp4_type("tfhd"): case mp4_type("tfdt"):
        case mp4_type("trun"): case mp4_type("sidx"): case mp4_type("tfra"): case mp4_type("mfro"): case mp4_type("keys"): case mp4_type("mhdr"):
        case mp4_type("ctry"): case mp4_type("lang"): case mp4_type("mean"): case mp4_type("name"): case mp4_type("itif"): case mp4_type("data"):
        case mp4_type("chpl"): case mp4_type("ID32"): case mp4_type("titl"): case mp4_type("dscp"): case mp4_type("cprt"): case mp4_type("perf"):
        case mp4_type("auth"): case mp4_type("gnre"): case mp4_type("rtng"): case mp4_type("clsf"): case mp4_type("kywd"): case mp4_type("loci"):
        case mp4_type("albm"): case mp4_type("yrrc"): case mp4_type("urat"): case mp4_type("thmb"): case mp4_type("coll"): case mp4_type("orie"):
            return true;
        default:
            return false;
    }
}

struct Shape {
    bool container = false;
    uint64_t skip = 0;   // bytes of fixed fields in front of the children
    Understanding state = Understanding::Opaque;
    Mp4Problem problem = Mp4Problem::None;   // != None: a Damaged or Opaque leaf with this problem
    MetaForm form = MetaForm::None;
    bool meta_form_by_fit = false;
    uint16_t qt_entry_version = 0;
};

Shape container_shape(uint64_t skip, const Mp4Box& b) {
    Shape s;
    if (b.payload.length < skip) {
        s.state = Understanding::Damaged;
        s.problem = Mp4Problem::ShortBody;
        return s;
    }
    s.container = true;
    s.skip = skip;
    s.state = Understanding::Understood;
    return s;
}

// The fixed part of a sound sample entry in front of its extension boxes.  `stsd_version`: the version of the enclosing `stsd`.
Shape audio_entry_shape(const ByteSource& src, const Mp4Box& b, bool quicktime, int stsd_version) {
    if (b.payload.length < kAudioEntryFixed) return container_shape(UINT64_MAX, b);   // ShortBody
    const Chunk c = read_chunk(src, b.payload.offset + 8, 24);   // the version (offset 8 of the payload) ... sizeOfStructOnly (offset 28)
    if (c.data.size() < 2) return container_shape(UINT64_MAX, b);
    const unsigned version = be16(c.data.data());
    // Decision 8 (owner, 2026-10-15): as FFmpeg (mov.c, ff_mov_read_stsd_entries), a sound description of version 1 or 2 in an `stsd` of version 0
    // has the QuickTime layout also in a file without the brand `qt  ` (ISO's AudioSampleEntryV1 lives in an `stsd` of version 1).
    const bool by_version = !quicktime && stsd_version == 0 && (version == 1 || version == 2);
    if (!quicktime && !by_version) return container_shape(kAudioEntryFixed, b);
    Shape shape;
    if (version == 0) {
        shape = container_shape(kAudioEntryFixed, b);
    } else if (version == 1) {
        shape = container_shape(kQuickTimeV1Fixed, b);
    } else if (version == 2) {
        const Chunk s = read_chunk(src, b.payload.offset + kAudioEntryFixed, 4);
        if (s.data.size() < 4) return container_shape(UINT64_MAX, b);
        const uint64_t size_of_struct = be32(s.data.data());   // counted from the first byte of the entry
        if (size_of_struct < b.header_size + kQuickTimeV2Fixed) return container_shape(UINT64_MAX, b);
        shape = container_shape(size_of_struct - b.header_size, b);
    } else {
        shape.problem = Mp4Problem::EntryVersion;
        return shape;
    }
    if (by_version) shape.qt_entry_version = static_cast<uint16_t>(version);
    return shape;
}

// The bytes [pos, end) are a sequence of boxes that fills them exactly (each size at least its header, none past `end`, no size 0).  Each header
// read is charged to budget.scan_bytes.
bool fills_with_boxes(const ByteSource& src, uint64_t pos, uint64_t end, Budget& budget) {
    Window win(src, end);
    while (pos < end) {
        if (end - pos < kBoxMin) return false;
        budget.scan_bytes.add(kBoxMin);
        const std::byte* h = win.get(pos, 8);
        if (h == nullptr) return false;
        uint64_t size = be32(h);
        if (size == 1) {
            const std::byte* h16 = win.get(pos, 16);
            if (h16 == nullptr) return false;
            size = be64(h16 + 8);
            if (size < 16) return false;
        } else if (size < kBoxMin) {   // 0 (to the end) is a top-level size only
            return false;
        }
        if (size > end - pos) return false;
        pos += size;
    }
    return true;
}

// QuickTime `meta` has no version and flags and starts with `hdlr`; the ISO one has them (digest 6.2).
Shape meta_shape(const ByteSource& src, const Mp4Box& b, Budget& budget) {
    Shape s;
    const uint64_t n = b.payload.length;
    if (n == 0 || n == 4) {   // empty (an ISO meta with nothing behind its version and flags)
        s.state = Understanding::Understood;
        return s;
    }
    const Chunk c = read_chunk(src, b.payload.offset, static_cast<size_t>(std::min<uint64_t>(n, 12)));
    if (c.data.size() >= 8 && be32(c.data.data() + 4) == kHdlr) {
        s.container = true;
        s.state = Understanding::Understood;
        s.form = MetaForm::QuickTime;
        return s;
    }
    if (c.data.size() >= 12 && be32(c.data.data()) == 0 && be32(c.data.data() + 8) == kHdlr) {
        s.container = true;
        s.skip = 4;
        s.state = Understanding::Understood;
        s.form = MetaForm::Iso;
        return s;
    }
    // Decision 7 (owner, 2026-10-15): `hdlr` is in neither place; the form is the one in which the children fill the box as boxes, if exactly one
    // of the two does
    const uint64_t end = b.payload.offset + n;
    const bool quicktime = fills_with_boxes(src, b.payload.offset, end, budget);
    const bool iso = n >= 4 && fills_with_boxes(src, b.payload.offset + 4, end, budget);
    if (quicktime != iso) {
        s.container = true;
        s.skip = iso ? 4 : 0;
        s.state = Understanding::Understood;
        s.form = iso ? MetaForm::Iso : MetaForm::QuickTime;
        s.meta_form_by_fit = true;
        return s;
    }
    s.problem = Mp4Problem::MetaForm;
    return s;
}

Shape shape_of(const ByteSource& src, const Mp4Box& b, uint32_t parent, const Mp4WalkContext& ctx, Budget& budget) {
    Shape s;
    if (b.type == kUuid) return s;   // opaque, named by its user type
    if (parent == kIlst) {
        if (b.type == kFree || b.type == kSkip) {
            s.state = Understanding::Understood;
            return s;
        }
        return container_shape(0, b);   // an item: `data`, `mean`, `name` or `itif` children; its type is a 4CC or the 1-based index of a key
    }
    if (parent == kStsd) {   // a sample entry whatever its type is called: in front of the containers known by their type (read_stsd relies on the fixed part)
        if (ctx.handler != kSoun) return s;   // the entries of other tracks are not read
        return audio_entry_shape(src, b, ctx.quicktime, ctx.stsd_version);
    }
    if (b.type == kMeta) return meta_shape(src, b, budget);
    if (b.type == kStsd || b.type == kDref) return container_shape(8, b);   // version, flags, entry count; the entries honour their own sizes
    if (is_plain_container(b.type)) return container_shape(0, b);
    if (parent == kTref || is_known_leaf(b.type)) s.state = Understanding::Understood;
    return s;
}

bool all_zero(const std::byte* p, size_t n) noexcept {
    for (size_t i = 0; i < n; ++i) {
        if (p[i] != std::byte{0}) return false;
    }
    return true;
}

}  // namespace

std::string mp4_type_name(uint32_t type) {
    std::array<char, 4> plain{};   // nearly every type is four ASCII characters
    bool ascii = true;
    for (size_t i = 0; i < plain.size(); ++i) {
        const unsigned c = (type >> (24 - 8 * i)) & 0xFF;
        plain[i] = static_cast<char>(c);
        ascii = ascii && c >= 0x20 && c <= 0x7E;
    }
    if (ascii) return std::string(plain.data(), plain.size());
    std::string s;
    bool printable = true;
    for (int shift = 24; shift >= 0; shift -= 8) {
        const unsigned c = (type >> shift) & 0xFF;
        if (c == 0xA9) {
            s += "\xC2\xA9";
        } else if (c >= 0x20 && c <= 0x7E) {
            s += static_cast<char>(c);
        } else {
            printable = false;
        }
    }
    if (printable) return s;
    char buf[16];
    std::snprintf(buf, sizeof buf, "0x%08X", type);
    return buf;
}

Severity mp4_problem_severity(Mp4Problem problem) noexcept { return problem == Mp4Problem::TrailingZeros ? Severity::Info : Severity::Warning; }

Mp4Walk walk_boxes(const ByteSource& src, ByteRange range, uint32_t parent, uint32_t depth, const Limits& limits, Budget& budget, Mp4WalkContext ctx) {
    Mp4Walk walk;
    uint64_t end = 0;
    if (!checked_add(range.offset, range.length, end)) end = UINT64_MAX;
    end = std::min(end, src.size());
    uint64_t pos = range.offset;
    if (pos >= end) {
        walk.end = std::max(pos, end);
        return walk;
    }
    if (depth >= limits.max_nesting_depth) {
        throw Failure(AG4_LIMIT_EXCEEDED, "boxes nested deeper than " + std::to_string(limits.max_nesting_depth), static_cast<int64_t>(pos));
    }

    Window win(src, end);
    for (;;) {
        if (pos >= end) {
            walk.end = end;
            break;
        }
        const uint64_t avail = end - pos;
        budget.memory.add(memory_bytes<Mp4Box>());   // every box of the walk is kept, the bad box and the trailing bytes included
        Mp4Box b;
        b.range = {pos, avail};   // the bad box and the trailing bytes run to the end of the container

        if (avail < kBoxMin) {   // fewer than 8 bytes: no box header
            const std::byte* p = win.get(pos, static_cast<size_t>(avail));
            b.problem = (p != nullptr && all_zero(p, static_cast<size_t>(avail))) ? Mp4Problem::TrailingZeros : Mp4Problem::TrailingBytes;
            b.state = Understanding::Opaque;
            b.payload = b.range;
            b.declared = avail;
            walk.boxes.push_back(std::move(b));
            walk.end = pos;
            walk.stopped_early = true;
            break;
        }
        budget.scan_bytes.add(kBoxMin);

        auto bad = [&](Mp4Problem problem) {
            b.problem = problem;
            b.state = Understanding::Damaged;
            b.payload = {std::min(pos + b.header_size, end), avail - std::min(b.header_size, avail)};
            walk.boxes.push_back(std::move(b));
            walk.end = pos;
            walk.stopped_early = true;
        };

        const std::byte* h = win.get(pos, 8);
        if (h == nullptr) {   // the source is shorter than it said
            b.type = 0;
            b.header_size = kBoxMin;
            bad(Mp4Problem::TruncatedHeader);
            break;
        }
        const uint32_t size32 = be32(h);
        b.type = be32(h + 4);
        b.header_size = kBoxMin;
        uint64_t size = size32;
        if (size32 == 1) {
            const std::byte* h16 = win.get(pos, 16);
            if (h16 == nullptr) {
                bad(Mp4Problem::TruncatedHeader);
                break;
            }
            size = be64(h16 + 8);
            b.header_size = 16;
            b.large = true;
        } else if (size32 == 0) {
            if (depth != 0) {
                b.declared = 0;
                bad(Mp4Problem::SizeZeroNested);
                break;
            }
            size = avail;
            b.to_end = true;
        }
        if (b.type == kUuid) {
            const uint64_t need = b.header_size + 16;
            const std::byte* hu = win.get(pos, static_cast<size_t>(need));
            if (hu == nullptr) {
                b.declared = size;
                bad(Mp4Problem::TruncatedHeader);
                break;
            }
            std::copy(hu + b.header_size, hu + need, b.usertype.begin());
            b.header_size = need;
        }
        b.declared = size;
        if (size < b.header_size) {
            bad(b.large ? Mp4Problem::ExtendedSizeTooSmall : Mp4Problem::SizeTooSmall);
            break;
        }
        if (size > avail) {
            uint64_t box_end = 0;
            const bool past_file = !checked_add(pos, size, box_end) || box_end > src.size();
            bad(past_file ? Mp4Problem::PastFile : Mp4Problem::PastParent);
            break;
        }
        b.range = {pos, size};
        b.payload = {pos + b.header_size, size - b.header_size};

        const Shape shape = shape_of(src, b, parent, ctx, budget);
        b.state = shape.state;
        b.meta_form = shape.form;
        b.meta_form_by_fit = shape.meta_form_by_fit;
        b.qt_entry_version = shape.qt_entry_version;
        b.problem = shape.problem;
        if (shape.container) {
            b.container = true;
            b.body = {b.payload.offset + shape.skip, b.payload.length - shape.skip};
        }

        if (depth == 0 && b.type == kFtyp) {
            ctx.quicktime = mp4_is_quicktime(src, b);
        } else if (parent == kMdia && b.type == kHdlr && b.payload.length >= 12) {
            const Chunk c = read_chunk(src, b.payload.offset + 8, 4);
            if (c.data.size() == 4) ctx.handler = be32(c.data.data());
        }

        if (b.container) {
            Mp4WalkContext inner_ctx = ctx;
            if (b.type == kStsd) {   // the entries need the version of their stsd (Decision 8)
                const Chunk v = read_chunk(src, b.payload.offset, 1);
                inner_ctx.stsd_version = v.data.empty() ? -1 : static_cast<int>(u8(v.data[0]));
            }
            Mp4Walk inner = walk_boxes(src, b.body, b.type, depth + 1, limits, budget, inner_ctx);
            b.children = std::move(inner.boxes);
        }
        pos += size;
        walk.boxes.push_back(std::move(b));
    }
    return walk;
}

bool mp4_is_quicktime(const ByteSource& src, const Mp4Box& ftyp) {
    const Chunk c = read_chunk(src, ftyp.payload.offset, static_cast<size_t>(std::min<uint64_t>(ftyp.payload.length, 256)));
    constexpr uint32_t qt = mp4_type("qt  ");
    if (c.data.size() >= 4 && be32(c.data.data()) == qt) return true;
    for (size_t i = 8; i + 4 <= c.data.size(); i += 4) {   // major brand, minor version, then the compatible brands
        if (be32(c.data.data() + i) == qt) return true;
    }
    return false;
}

const Mp4Box* find_box(const std::vector<Mp4Box>& boxes, uint32_t type) noexcept {
    for (const Mp4Box& b : boxes) {
        if (b.type == type && b.problem == Mp4Problem::None) return &b;
    }
    return nullptr;
}

std::vector<const Mp4Box*> find_boxes(const std::vector<Mp4Box>& boxes, uint32_t type) {
    std::vector<const Mp4Box*> r;
    for (const Mp4Box& b : boxes) {
        if (b.type == type && b.problem == Mp4Problem::None) r.push_back(&b);
    }
    return r;
}

namespace {

std::string box_name(const Mp4Box& b) {
    if (b.problem == Mp4Problem::TrailingZeros || b.problem == Mp4Problem::TrailingBytes) return "trailing bytes";
    if (b.type == kUuid) {
        std::string s = "uuid:";
        char buf[4];
        for (size_t i = 0; i < b.usertype.size(); ++i) {
            if (i == 4 || i == 6 || i == 8 || i == 10) s += '-';
            std::snprintf(buf, sizeof buf, "%02x", u8(b.usertype[i]));
            s += buf;
        }
        return s;
    }
    if (b.type == 0 && b.problem == Mp4Problem::None) return "terminator";
    return mp4_type_name(b.type);
}

}  // namespace

LayoutNode mp4_layout_node(const Mp4Box& box) {
    LayoutNode n{box_name(box), box.range, box.state, {}};
    if (box.container && !box.children.empty()) {
        n.children.reserve(box.children.size() + 1);
        n.children.push_back({"header", {box.range.offset, box.body.offset - box.range.offset}, Understanding::Understood, {}});
        for (const Mp4Box& c : box.children) n.children.push_back(mp4_layout_node(c));
    }
    return n;
}

uint64_t mp4_layout_memory(const std::vector<Mp4Box>& boxes) {
    uint64_t n = 0;
    for (const Mp4Box& b : boxes) {
        n += memory_bytes<LayoutNode>() + box_name(b).size();
        if (b.container && !b.children.empty()) n += memory_bytes<LayoutNode>() + std::string_view("header").size() + mp4_layout_memory(b.children);
    }
    return n;
}

std::vector<LayoutNode> mp4_layout_nodes(const std::vector<Mp4Box>& boxes) {
    std::vector<LayoutNode> nodes;
    nodes.reserve(boxes.size());
    for (const Mp4Box& b : boxes) nodes.push_back(mp4_layout_node(b));
    return nodes;
}

namespace {

// The boxes above the ones being looked at, up to the top of the tree.
struct Above {
    const Above* up;
    const Mp4Box& box;
};

std::string path_of(const Above* above, const std::string& parent_path) {
    if (!above) return parent_path;
    std::string path = path_of(above->up, parent_path);
    if (!path.empty()) path += '/';
    return path + box_name(above->box);
}

// The names and paths are built only for a box with something to say: a file without a problem has none, and it has some fifty boxes.
void diagnose(const std::vector<Mp4Box>& boxes, const Above* above, const std::string& parent_path, Diagnostics& out) {
    for (const Mp4Box& b : boxes) {
        const Above here{above, b};
        if (b.problem == Mp4Problem::None && !b.meta_form_by_fit && b.qt_entry_version == 0) {
            diagnose(b.children, &here, parent_path, out);
            continue;
        }
        const std::string name = box_name(b);
        const std::string path = path_of(&here, parent_path);
        const std::string what = "box '" + name + "'";
        const std::string room = std::to_string(b.range.length);
        std::string text;
        switch (b.problem) {
            case Mp4Problem::None: break;
            case Mp4Problem::TrailingZeros: text = room + " zero bytes at the end of the container (a list terminator), too few for a box"; break;
            case Mp4Problem::TrailingBytes: text = room + " bytes at the end of the container, too few for a box header"; break;
            case Mp4Problem::TruncatedHeader: text = what + ": the header does not fit the container"; break;
            case Mp4Problem::SizeTooSmall: text = what + " declares size " + std::to_string(b.declared) + ", below the minimum of " + std::to_string(b.header_size); break;
            case Mp4Problem::ExtendedSizeTooSmall:
                text = what + " declares a 64-bit size of " + std::to_string(b.declared) + ", below the minimum of " + std::to_string(b.header_size);
                break;
            case Mp4Problem::SizeZeroNested: text = what + " has size 0 (to the end of the file) below the top level"; break;
            case Mp4Problem::PastParent:
                text = what + " declares size " + std::to_string(b.declared) + " but only " + room + " bytes are left in its container";
                break;
            case Mp4Problem::PastFile:
                text = what + " declares size " + std::to_string(b.declared) + " but only " + room + " bytes are left in the file";
                break;
            case Mp4Problem::ShortBody: text = what + " is too short for the fields in front of its children"; break;
            case Mp4Problem::MetaForm: text = what + ": 'hdlr' is neither the first child nor behind version and flags, not interpreted"; break;
            case Mp4Problem::EntryVersion: text = what + ": the version of the sound description is not 0, 1 or 2, not interpreted"; break;
        }
        if (b.problem != Mp4Problem::None) out.add(mp4_problem_severity(b.problem), b.range.offset, path, std::move(text));
        if (b.meta_form_by_fit)
            out.add(Severity::Info, b.range.offset, path,
                    what + ": 'hdlr' is neither the first child nor behind version and flags; the children fill the box only " +
                        (b.meta_form == MetaForm::Iso ? "behind" : "without") + " version and flags: read in that form");
        if (b.qt_entry_version != 0)
            out.add(Severity::Info, b.range.offset, path,
                    what + ": a sound description of version " + std::to_string(b.qt_entry_version) +
                        " in an 'stsd' of version 0, in a file without the brand 'qt  ': read in the QuickTime layout (as FFmpeg)");
        diagnose(b.children, &here, parent_path, out);
    }
}

}  // namespace

void box_diagnostics(const std::vector<Mp4Box>& boxes, const std::string& parent_path, Diagnostics& out) { diagnose(boxes, nullptr, parent_path, out); }

}  // namespace ag4
