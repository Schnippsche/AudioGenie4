// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The boxes (atoms) of the MP4 family: ISO base media, QuickTime, 3GP (M2.6c, digest docs/formats/mp4-sources.md section 1, plan Decision 6).  The header
// (32 or 64 bit size, size 0 = to the end of the file at the top level only, at least 8 or 16 bytes, `uuid` with its 16-byte user type), the walk
// over a range with the container table of the digest, and the layout nodes.  A pure function of a ByteSource: every size from the file is checked
// against the parent and the file in 64-bit arithmetic (L3), and the walk is bounded by the nesting depth and the scan budget (L11).
//
// The walk returns the whole tree of boxes below a range.  What it does not interpret are the boxes' contents: the tables, the headers, the
// codec configurations and the metadata items are leaves whose bytes (`Mp4Box::payload`) the later units read; the fields that stand in front of
// the children of a box (the entry count of `stsd` and `dref`, the version and flags of an ISO `meta`, the fixed part of an audio sample entry)
// are skipped here and belong to the box's "header" in the layout.
//
// Where a box does not fit, the walk of that container ends: the bad box becomes a Damaged leaf from its start to the end of the container (its
// `range` clamped, so that a reader may still use the data of a truncated `mdat`), with `problem` set; fewer than 8 bytes at the end of a container
// are an Opaque leaf "trailing bytes".  Nothing is guessed.  `box_diagnostics` turns the problems of a tree into diagnostics.

#include "core/budget.hpp"
#include "core/limits.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "model/range.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ag4 {

// The type of a box as the big-endian value of its four bytes: mp4_type("moov").  The (c) of the QuickTime and iTunes items is the byte 0xA9.
constexpr uint32_t mp4_type(const char (&s)[5]) noexcept {
    return (static_cast<uint32_t>(static_cast<unsigned char>(s[0])) << 24) | (static_cast<uint32_t>(static_cast<unsigned char>(s[1])) << 16) |
           (static_cast<uint32_t>(static_cast<unsigned char>(s[2])) << 8) | static_cast<uint32_t>(static_cast<unsigned char>(s[3]));
}

// The four bytes as text for layout nodes and diagnostics: printable ASCII as is, 0xA9 as the UTF-8 (c) sign, any other value as 0x........
std::string mp4_type_name(uint32_t type);

// What is wrong with a box (None: nothing).  The severity is Info for TrailingZeros and Warning for the others (mp4_problem_severity).
enum class Mp4Problem : uint8_t {
    None = 0,
    TrailingZeros,         // fewer than 8 bytes left in the container, all zero (the 32-bit terminator of an old user data list)
    TrailingBytes,         // fewer than 8 bytes left in the container
    TruncatedHeader,       // the header does not fit the container (16 bytes with a 64-bit size, 24 for a uuid, 32 for both)
    SizeTooSmall,          // the size is below the header (8, 24 for a uuid; a 32-bit size of 2 to 7)
    ExtendedSizeTooSmall,  // size 1 and a 64-bit size below the header (16, 32 for a uuid)
    SizeZeroNested,        // size 0 below the top level
    PastParent,            // the size runs past the end of the container
    PastFile,              // the size runs past the end of the file
    ShortBody,             // a box with fixed fields in front of its children (stsd, dref, meta, audio sample entry) is too short for them
    MetaForm,              // a `meta` whose `hdlr` is neither the first child nor behind a version and flags field, and whose children fill it as
                           // boxes in both forms or in neither: not interpreted
    EntryVersion,          // the version of a QuickTime sound description is not 0, 1 or 2
};

// Which `meta` form the walk found (digest 6.2: by where `hdlr` sits).
enum class MetaForm : uint8_t { None = 0, QuickTime, Iso };

struct Mp4Box {
    uint32_t type = 0;                    // 0 for "trailing bytes" (no header was read)
    std::array<std::byte, 16> usertype{}; // `uuid`: the extended type (zeros otherwise)
    ByteRange range;                      // the whole box: header and payload; clamped to the end of the container (see problem PastParent, PastFile)
    uint64_t header_size = 0;             // 8; 16 with a 64-bit size; plus 16 for `uuid`
    ByteRange payload;                    // behind the header (and the user type); clamped like `range`
    uint64_t declared = 0;                // the size as the file states it (the 64-bit value of size 1; for size 0 the distance to the end of the container)
    bool large = false;                   // size 1: a 64-bit size follows the type
    bool to_end = false;                  // size 0: the box extends to the end of the container (top level only)
    bool container = false;               // the walk descended into it (`children` is its content; a container may have none)
    ByteRange body;                       // container: where the children start (behind the fixed fields) to the end of the box; else empty
    MetaForm meta_form = MetaForm::None;
    bool meta_form_by_fit = false;        // a `meta` whose `hdlr` is in neither place: the form in which its children fill it (Decision 7, an Info)
    uint16_t qt_entry_version = 0;        // 1 or 2: a sound entry read in the QuickTime layout by its version alone (Decision 8, an Info)
    Understanding state = Understanding::Opaque;
    Mp4Problem problem = Mp4Problem::None;
    std::vector<Mp4Box> children;
};

Severity mp4_problem_severity(Mp4Problem problem) noexcept;

// What the walk learns on the way and hands on to the boxes behind and below: the shapes of QuickTime apply only to QuickTime files (Decision 6).
struct Mp4WalkContext {
    bool quicktime = false;   // `qt  ` is the major or a compatible brand: sound descriptions of version 1 and 2 have their extra fields.  The walk sets
                              // it itself when it meets `ftyp` at the top level; a caller that starts at a lower level, or knows better (a QuickTime
                              // file without `ftyp`), passes it.
    uint32_t handler = 0;     // the handler type of the enclosing `mdia` (`soun`, `vide`, ...), 0 if not seen yet.  The walk sets it when it meets
                              // `hdlr` as a child of `mdia`; only the entries of `soun` tracks are walked into.
    int stsd_version = -1;    // the version of the enclosing `stsd` (-1: none).  The walk sets it for the entries of an `stsd`: a sound description
                              // of version 1 or 2 in an `stsd` of version 0 has the QuickTime layout in any file (Decision 8 of 2026-10-15, FFmpeg).
};

struct Mp4Walk {
    std::vector<Mp4Box> boxes;   // in file order, including the bad box or the trailing bytes that ended the walk (always the last)
    uint64_t end = 0;            // the end of the range (limited to the size of the source), or where the bad box starts
    bool stopped_early = false;  // the walk ended at a box that does not fit or at trailing bytes
};

// The boxes in `range` (limited to the size of the source), their container children walked recursively.  `parent` is the type of the box whose
// children these are (0 for the top level of the file) and decides what a child is: ilst items are containers, `tref` children are understood
// leaves.  `depth` is the nesting level of this walk (0 = the top level of the file, where size 0 is allowed); a walk of a non-empty range at
// depth >= limits.max_nesting_depth throws Failure(AG4_LIMIT_EXCEEDED).  Each box header read is charged to budget.scan_bytes (8 bytes), so a file
// of nothing but boxes ends in Failure(AG4_WORK_BUDGET_EXCEEDED); each box kept is charged to budget.memory (memory_bytes<Mp4Box>(), before it is
// made), beyond limits.max_memory_per_handle Failure(AG4_LIMIT_EXCEEDED).  Reads in windows of 4 KiB at most; the contents of leaves are not read.
//
// Containers: moov trak mdia minf dinf stbl edts tref mvex moof traf mfra udta ilst (and every child of an ilst except `free`/`skip`), wave sinf
// schi, `meta` (QuickTime form: children at once; ISO form: behind version and flags; `hdlr` in neither place: the form in which the children fill
// the box as boxes if exactly one does (Decision 7 of 2026-10-15, meta_form_by_fit), else Opaque with MetaForm), `stsd` and `dref` (behind
// version, flags and entry count; each entry honours its own size) and the sound sample entries of `stsd` in a `soun` track (behind 28 bytes of
// AudioSampleEntry; in a QuickTime file, and for an entry of version 1 or 2 in an `stsd` of version 0 in any file (Decision 8, qt_entry_version),
// 44 for version 1 and the sizeOfStructOnly of version 2).  `mdat` is an understood leaf; unknown types,
// `uuid` boxes, `cmov`, `rmra` and the entries of other tracks are Opaque leaves.
Mp4Walk walk_boxes(const ByteSource& src, ByteRange range, uint32_t parent, uint32_t depth, const Limits& limits, Budget& budget,
                   Mp4WalkContext context = {});

// `ftyp`: true if `qt  ` is the major brand or among the compatible brands (reads at most 256 bytes of the payload).
bool mp4_is_quicktime(const ByteSource& src, const Mp4Box& ftyp);

// The first / all children of the given type (nullptr / empty if none).
const Mp4Box* find_box(const std::vector<Mp4Box>& boxes, uint32_t type) noexcept;
std::vector<const Mp4Box*> find_boxes(const std::vector<Mp4Box>& boxes, uint32_t type);

// The layout of a tree: one node per box named by its type (a `uuid` box by its user type, "uuid:xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx"); a
// container has the child "header" (everything in front of its children) and then its children; Damaged and Opaque as the walk decided
// (trailing bytes: "trailing bytes").  The nodes of one level cover every byte of the walked range.
LayoutNode mp4_layout_node(const Mp4Box& box);
std::vector<LayoutNode> mp4_layout_nodes(const std::vector<Mp4Box>& boxes);
// The memory estimate of mp4_layout_nodes(boxes) for budget.memory: memory_bytes<LayoutNode>() and the length of the name per node.
uint64_t mp4_layout_memory(const std::vector<Mp4Box>& boxes);

// One diagnostic per problem in the tree, with the path of the enclosing boxes ("moov/trak") as structure path.  `parent_path` is the path of the
// box whose children `boxes` are ("" at the top level).
void box_diagnostics(const std::vector<Mp4Box>& boxes, const std::string& parent_path, Diagnostics& out);

}  // namespace ag4
