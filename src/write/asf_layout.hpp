// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The layout of an ASF file whose tag objects change (step 10, plan docs/formats/asf-write.md, G1 to G6).  It knows nothing of attributes:
// it gets the finished objects.
//
// A window is the longest run of adjacent tag objects and Padding Objects around a changed object (G1).  In place, when what the new objects leave of every
// window is nothing or a Padding Object, 24 bytes to 24 + MaxPadding (G2); else each window gets one of PaddingAsf bytes (G3).  New objects stand at the end of
// the header, or of the Header Extension Object, which is made where the file has none (G6).  The sizes, the object count and the File Size follow (G4).

#include "config/values.hpp"
#include "core/limits.hpp"
#include "formats/asf_object.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "tags/asf_attributes_write.hpp"
#include "write/plan.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace ag4 {

// The objects of the Header Object or of one Header Extension Object.
struct AsfRun {
    uint64_t owner = 0;               // where the object begins that holds them
    ByteRange range;                  // of the objects
    std::vector<AsfObject> objects;   // those that fit
    bool whole = true;                // they fill the range
};

struct AsfHeaderMap {
    uint64_t size = 0;                // of the Header Object, and the number of objects it states
    uint32_t count = 0;
    std::vector<AsfRun> runs;         // the header first, then every Header Extension Object in it
    std::optional<ByteRange> language_list;
    AsfLanguages languages;
    std::optional<uint64_t> file_properties;   // the File Properties Object the reader takes
    bool broadcast = false, is_signed = false;

    uint64_t begin() const { return runs.front().owner; }
    uint64_t end() const { return begin() + size; }
};

// The header as the reader finds it (walk_asf_objects).
AsfHeaderMap map_asf_header(const ByteSource& src, const FileModel& model, const Limits& limits);

// The Language List Object with the languages of `map.languages` behind those of the file.
std::vector<std::byte> grown_language_list(const ByteSource& src, const AsfHeaderMap& map);

struct AsfObjectChange {
    std::optional<ByteRange> old;     // nothing: a new object
    bool in_extension = false;        // where a new one goes
    std::vector<std::byte> bytes;     // empty: the old object goes
};

// The steps of the Header Object.  `behind`: the bytes of the new file that are no part of the header (File Size).  Failure(Unsupported) for a new object where
// the objects do not fill their run.
std::vector<Step> lay_out_asf_header(const ByteSource& src, const AsfHeaderMap& map, std::vector<AsfObjectChange> changes, uint64_t behind, const ConfigValues& config);

}  // namespace ag4
