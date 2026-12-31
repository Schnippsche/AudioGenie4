// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The WritePlan of concept 6.1 (M3): the complete new file as an ordered list of steps.  Every byte of the original is accounted for: copied
// (Copy), replaced by new bytes (Emit names the original range it supersedes; an insertion supersedes an empty range) or removed (Removed, with
// the request or policy that asked for it).  Writers are pure planners that produce one; the verifier (write/verify_plan) checks it and the
// executor (write/executor) carries it out in place or as a rebuild.  PatchField (the sizes of a rebuilt RIFF/IFF form, M4) is built; the
// DerivedField of the concept is not.

#include "model/range.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace ag4 {

enum class RangeKind : uint8_t { Audio = 1, ContainerMeta, Tag, Padding, Opaque, Trailing };   // concept 6.1
enum class StepKind : uint8_t { Copy = 1, Emit, Removed };
enum class PlanMode : uint8_t { InPlace = 1, Rebuild };   // see WritePlan::mode

enum class Endian : uint8_t { Little = 1, Big };

// A size that is known only after the layout (concept 6.1 PatchField, verifier rule 3): the `width` bytes at `at` inside the bytes of the Emit step
// `step` hold `value`, and `value` is the length in the new file of the steps [from_step, to_step) less their first `skip` bytes (a RIFF size measures
// from behind its own field: skip 8 of the 12 header bytes).  The planner sets `value`; the verifier recomputes it from the steps; the executor writes
// it (apply_patches) before anything reaches the disk.  A patch lies only in an Emit of RangeKind ContainerMeta, never in copied bytes.
struct PatchField {
    size_t step = 0;
    uint64_t at = 0;
    uint8_t width = 4;                 // 4 or 8
    Endian endian = Endian::Little;
    uint64_t value = 0;
    size_t from_step = 0, to_step = 0;
    uint64_t skip = 0;
    std::string what;                  // "the RIFF size", for the messages
};

struct Step {
    StepKind kind = StepKind::Copy;
    ByteRange source;                 // Copy: the original bytes copied; Emit: the original range it supersedes (length 0 = an insertion at source.offset);
                                      // Removed: the original bytes that disappear
    RangeKind range = RangeKind::Opaque;
    std::vector<std::byte> bytes;     // Emit only
    std::string reason;               // Removed only: the request or policy ("SecondaryTagPolicy::Remove", "extended header dropped")
};

struct WritePlan {
    std::vector<Step> steps;          // in the order of the new file
    uint64_t old_size = 0;
    std::vector<std::string> warnings, infos;   // for the save report
    // The planner's decision: InPlace exactly when the strategy is not AlwaysRebuild and the finished plan is in_place_capable().  The executor
    // writes in place only when mode == InPlace (and asserts in_place_capable()).  A plan made by hand is a Rebuild unless it says otherwise.
    PlanMode mode = PlanMode::Rebuild;
    // MP4 (step 8a, S14): the save changes or removes iTunSMPB, where the encoder delay and padding stand; the check after the save leaves out these two.
    std::vector<ByteRange> named_objects;   // ASF: the attribute objects the caller changes or removes, for the check: every other one must stay
    bool gapless_changed = false;
    // FLAC in Ogg (step 9): the save adds or removes PICTURE packets, so the count and the flag of the last block may differ (verify_ogg_pages).
    bool ogg_pictures_changed = false;
    std::vector<PatchField> patches;   // applied by the executor (apply_patches); a plan with patches is never in place (concept 6.4)

    // The sum of the Copy lengths and the Emit bytes.  Failure(Internal) if it does not fit 64 bits.
    uint64_t new_size() const;
    // Structural only, and no patch (the decision is `mode`): every Copy keeps its offset, every Emit has the length of the range it supersedes and stands at its offset, nothing is removed, and the
    // steps end at old_size: the new file has the layout of the old one, only the bytes of the Emit steps differ.
    bool in_place_capable() const;
    // The sum of the Emit bytes.
    uint64_t changed_bytes() const;
};

Step copy_step(ByteRange source, RangeKind range);
Step emit_step(ByteRange superseded, RangeKind range, std::vector<std::byte> bytes);
Step removed_step(ByteRange source, RangeKind range, std::string reason);

// The bytes a step puts into the new file: Copy its source length, Emit its bytes, Removed nothing.
uint64_t new_length(const Step& s) noexcept;
// A copy of `plan` whose Emit bytes carry the patch values and whose patches are empty (the executor runs this one).  Failure(Internal) for a patch
// that does not lie inside the bytes of an Emit (verify_plan refuses such a plan before).
WritePlan apply_patches(const WritePlan& plan);
// `plan` itself when it has no patches (no copy of the Emit buffers), else apply_patches(plan) kept in `storage`.
const WritePlan& with_patches_applied(const WritePlan& plan, WritePlan& storage);
// Whether bytes are a whole ID3v2 tag: "ID3", a major version 2, 3 or 4, at least the 10 bytes of the header.  An ID3v2 tag inside a RIFF/IFF chunk
// is emitted apart from the chunk header "ID3 " (whose fourth byte is a blank), so the two cannot be confused.
bool is_id3v2_tag_bytes(std::span<const std::byte> bytes) noexcept;

}  // namespace ag4
