// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/plan.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"

#include <utility>

namespace ag4 {

uint64_t WritePlan::new_size() const {
    uint64_t total = 0;
    for (const Step& s : steps) {
        const uint64_t n = s.kind == StepKind::Copy ? s.source.length : (s.kind == StepKind::Emit ? uint64_t{s.bytes.size()} : 0);
        if (!checked_add(total, n, total)) throw Failure(AG4_INTERNAL, "the new size of the plan does not fit 64 bits");
    }
    return total;
}

bool WritePlan::in_place_capable() const {
    if (!patches.empty()) return false;   // a patched size lies outside the changed regions (concept 6.4)
    uint64_t at = 0;   // where the step begins in the old file and, as long as nothing moved, in the new one
    for (const Step& s : steps) {
        if (s.source.offset != at) return false;
        if (s.kind == StepKind::Emit && s.bytes.size() != s.source.length) return false;
        if (s.kind == StepKind::Removed && s.source.length != 0) return false;
        if (!checked_add(at, s.source.length, at)) return false;
    }
    return at == old_size;
}

uint64_t WritePlan::changed_bytes() const {
    uint64_t total = 0;
    for (const Step& s : steps)
        if (s.kind == StepKind::Emit && !checked_add(total, uint64_t{s.bytes.size()}, total))
            throw Failure(AG4_INTERNAL, "the changed bytes of the plan do not fit 64 bits");
    return total;
}

Step copy_step(ByteRange source, RangeKind range) { return Step{StepKind::Copy, source, range, {}, {}}; }

Step emit_step(ByteRange superseded, RangeKind range, std::vector<std::byte> bytes) {
    return Step{StepKind::Emit, superseded, range, std::move(bytes), {}};
}

Step removed_step(ByteRange source, RangeKind range, std::string reason) { return Step{StepKind::Removed, source, range, {}, std::move(reason)}; }

uint64_t new_length(const Step& s) noexcept {
    return s.kind == StepKind::Copy ? s.source.length : (s.kind == StepKind::Emit ? uint64_t{s.bytes.size()} : 0);
}

WritePlan apply_patches(const WritePlan& plan) {
    WritePlan out = plan;
    for (const PatchField& p : plan.patches) {
        if (p.step >= out.steps.size() || out.steps[p.step].kind != StepKind::Emit || (p.width != 4 && p.width != 8) ||
            p.at > out.steps[p.step].bytes.size() || out.steps[p.step].bytes.size() - p.at < p.width)
            throw Failure(AG4_INTERNAL, "a patch (" + p.what + ") does not lie inside the bytes of an Emit step");
        std::vector<std::byte>& b = out.steps[p.step].bytes;
        for (uint8_t i = 0; i < p.width; ++i) {
            const uint8_t shift = static_cast<uint8_t>(8 * (p.endian == Endian::Little ? i : p.width - 1 - i));
            b[static_cast<size_t>(p.at) + i] = static_cast<std::byte>((p.value >> shift) & 0xFF);
        }
    }
    out.patches.clear();
    return out;
}

const WritePlan& with_patches_applied(const WritePlan& plan, WritePlan& storage) {
    if (plan.patches.empty()) return plan;
    storage = apply_patches(plan);
    return storage;
}

bool is_id3v2_tag_bytes(std::span<const std::byte> b) noexcept {
    return b.size() >= 10 && b[0] == std::byte{'I'} && b[1] == std::byte{'D'} && b[2] == std::byte{'3'} && static_cast<uint8_t>(b[3]) >= 2 &&
           static_cast<uint8_t>(b[3]) <= 4;
}

}  // namespace ag4
