// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The positions in the fragments of an MP4 file and in their indexes (rules S38 to S45 of the plan 2026-12-26-mp4-write-8c.md): the base in `tfhd`, the
// `data_offset` of a `trun`, the `saio` of a `traf`, the entries of `tfra`, the distances and sizes of `sidx`.  It reads them once and gives, for a layout of the
// new file, the fields that change.  No box changes its length but a `tfra` of version 0 that gets a position above 32 bits: it becomes version 1.
//
// What cannot be interpreted is no fault of its own: problem() names the first such box, and only a save that moves bytes is refused for it.

#include "core/budget.hpp"
#include "formats/mp4_box.hpp"
#include "io/source.hpp"
#include "model/range.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ag4 {

struct Mp4FieldPatch {
    uint64_t at = 0;                // in the original; the same number of bytes there is replaced
    std::vector<std::byte> bytes;
};
struct Mp4BoxPatch {
    ByteRange box;                  // a whole top-level box that gets another length
    std::vector<std::byte> bytes;
};
struct Mp4FragmentMove {
    std::vector<Mp4FieldPatch> fields;   // ascending, apart from each other, none in one of `boxes`
    std::vector<Mp4BoxPatch> boxes;
    bool wrong_index = false;            // a `tfra` entry or a `sidx` that pointed at nothing before stays as it is (O6), a boundary of a `sidx` stays wrong (S43a)
};

// Where the bytes of the original stand in a layout of the new file, without the tags behind the boxes.
struct Mp4Boundary {
    uint64_t at = 0;
    bool exact = true;                   // false: inside bytes that get another length; `at` is the end of what is kept in front of them
};
struct Mp4Moves {
    std::function<std::optional<uint64_t>(uint64_t)> place;      // a byte that is copied; nothing for any other
    std::function<Mp4Boundary(uint64_t)> boundary;               // the point in front of a byte
};

// Per track ID, for each sample description whether its data lie in another file.
using Mp4ExternalDescriptions = std::unordered_map<uint32_t, std::vector<bool>>;

class Mp4FragmentPositions {
public:
    // `top`: the walked boxes of the file, which must outlive the object.
    Mp4FragmentPositions(const ByteSource& src, const std::vector<Mp4Box>& top, const Mp4ExternalDescriptions& external, Budget& budget);

    bool any() const noexcept { return any_; }                          // the file has a `moof`, a `sidx` or an `mfra`
    bool has_sidx() const noexcept { return !sidx_.empty(); }
    const std::string& problem() const noexcept { return problem_; }    // why the boxes cannot move, or ""
    // S37a: some data of a fragment may lie anywhere in the file, because what names them cannot be read.
    bool data_unknown() const noexcept { return data_unknown_; }
    // The bytes of this file that the runs and the `saio` boxes name, in no order: no room for a tag.
    const std::vector<ByteRange>& used() const noexcept { return used_; }
    // Failure(Unsupported) when a position cannot follow.
    Mp4FragmentMove move(const Mp4Moves& to);

private:
    struct Run {
        uint64_t first = 0, length = 0;          // the data in the original
        uint64_t offset_at = 0;                  // where `data_offset` stands; 0: there is none
        int32_t offset = 0;
        uint64_t box = 0;                        // the start of the `trun`, for the messages
    };
    struct Aux {
        uint64_t at = 0;                         // where the entries of the `saio` begin
        unsigned width = 4;
        std::vector<uint64_t> entries;
    };
    struct Traf {
        uint64_t moof = 0;
        bool first = false;                      // the first one of its `moof`: the implicit base is the `moof`
        bool moof_base = false;                  // default-base-is-moof
        bool external = false;
        uint64_t base_at = 0, base = 0;          // the explicit base; base_at 0: there is none
        std::vector<Run> runs;
        std::vector<Aux> aux;
    };
    struct Tfra {
        ByteRange box;
        bool wide = false, widened = false;      // 64 bits per number; it was made so here
        uint64_t entries_at = 0;                 // in the box
        uint64_t count = 0, entry = 0;           // the bytes of one entry
    };
    struct Mfra {
        const Mp4Box* box = nullptr;
        std::vector<Tfra> tfra;
    };
    struct Sidx {
        const Mp4Box* box = nullptr;
        uint64_t first_at = 0;                   // where `first_offset` stands
        unsigned width = 4;
        uint64_t first_offset = 0;
        uint64_t references_at = 0;
        std::vector<uint32_t> references;        // the first word of each: the type bit and the size
    };

    void read_moof(const Mp4Box& moof, const Mp4ExternalDescriptions& external);
    void read_mfra(const Mp4Box& mfra);
    void read_sidx(const Mp4Box& sidx);
    void cannot(const std::string& what) { if (problem_.empty()) problem_ = what; }
    void cannot_find_data(const std::string& what) {
        cannot(what);
        data_unknown_ = true;
    }
    std::vector<std::byte> load(ByteRange r) const;
    uint64_t run_length(const ByteRange& entries, uint32_t flags, uint32_t count, uint32_t entry_size, std::optional<uint32_t> size);

    void move_trafs(const Mp4Moves& to, Mp4FragmentMove& out) const;
    void move_mfra(Mfra& m, const Mp4Moves& to, Mp4FragmentMove& out);
    bool move_sidx(const Sidx& s, const Mp4Moves& to, Mp4FragmentMove& out) const;   // true: a size changed

    const ByteSource& src_;
    const std::vector<Mp4Box>& top_;
    Budget& budget_;
    std::string problem_;
    ByteRange broken_;                    // the bytes the last box declares and never got: a recording that broke off.  They move with that box
    bool any_ = false, has_ssix_ = false, data_unknown_ = false;
    std::unordered_map<uint32_t, uint32_t> default_size_, default_description_;   // of `trex`
    std::vector<uint64_t> moofs_;        // where they start, ascending
    std::vector<uint64_t> starts_;       // of all top-level boxes, and the end of the last one, ascending
    std::vector<Traf> trafs_;
    std::vector<Mfra> mfra_;
    std::vector<Sidx> sidx_;
    std::vector<ByteRange> used_;
};

}  // namespace ag4
