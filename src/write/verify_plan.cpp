// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/verify_plan.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"

#include <algorithm>
#include <string>

namespace ag4 {

namespace {

constexpr uint64_t kSynchsafeMax = (uint64_t{1} << 28) - 1;
constexpr uint64_t kId3HeaderSize = 10;

[[noreturn]] void bug(const std::string& what) { throw Failure(AG4_INTERNAL, "plan verifier: " + what); }

[[noreturn]] void bug(const std::string& what, size_t step) { bug("step " + std::to_string(step) + ": " + what); }

[[noreturn]] void too_big(const std::string& what) { throw Failure(AG4_LIMIT_EXCEEDED, "plan verifier: " + what); }

void check_audio_argument(const WritePlan& plan, const AudioRanges& audio) {
    if (!audio.exact) throw Failure(AG4_INTERNAL, "the verifier needs the exact audio ranges");
    uint64_t previous_end = 0;
    for (const ByteRange& a : audio.ranges) {
        if (a.length == 0) bug("an empty audio range at " + std::to_string(a.offset));
        uint64_t end = 0;
        if (!checked_add(a.offset, a.length, end) || end > plan.old_size) bug("an audio range lies outside the original file");
        if (a.offset < previous_end) bug("the audio ranges are not sorted and disjoint");
        previous_end = end;
    }
    if (!ranges_valid(audio, plan.old_size)) bug("the audio ranges are not valid (sorted, disjoint, not empty, inside the file)");
}

void check_shapes(const WritePlan& plan) {
    for (size_t i = 0; i < plan.steps.size(); ++i) {
        const Step& s = plan.steps[i];
        switch (s.kind) {
            case StepKind::Copy:
                if (s.source.length == 0) bug("a Copy of length 0", i);
                if (!s.bytes.empty()) bug("a Copy carries bytes", i);
                break;
            case StepKind::Removed:
                if (!s.bytes.empty()) bug("a Removed step carries bytes", i);
                if (s.reason.empty()) bug("a Removed step without a reason", i);
                if (s.range == RangeKind::Audio) bug("a Removed step of kind Audio (audio is never removed)", i);
                break;
            case StepKind::Emit:
                if (s.source.length == 0 && s.bytes.empty()) bug("an Emit of nothing at nothing", i);
                if (s.range == RangeKind::Audio) bug("an Emit of kind Audio (audio is never emitted)", i);
                break;
            default:
                bug("unknown step kind", i);
        }
    }
}

void check_coverage(const WritePlan& plan) {
    uint64_t position = 0;
    for (size_t i = 0; i < plan.steps.size(); ++i) {
        const Step& s = plan.steps[i];
        if (s.source.offset > position)
            bug("a gap in the original: the step begins at " + std::to_string(s.source.offset) + ", expected " + std::to_string(position), i);
        if (s.source.offset < position)
            bug("the source overlaps or goes backwards: it begins at " + std::to_string(s.source.offset) + ", the previous step ended at " +
                    std::to_string(position),
                i);
        if (!checked_add(position, s.source.length, position)) too_big("the source ranges overflow 64 bits");
    }
    if (position < plan.old_size) bug("the steps end at " + std::to_string(position) + ", short of old_size " + std::to_string(plan.old_size));
    if (position > plan.old_size) bug("the steps end at " + std::to_string(position) + ", beyond old_size " + std::to_string(plan.old_size));
}

void check_audio_containment(const WritePlan& plan, const AudioRanges& audio) {
    std::vector<ByteRange> ranges;   // touching ranges are one contiguous stream of audio: merged, so that an insertion between them is inside
    for (const ByteRange& a : audio.ranges) {
        if (!ranges.empty() && ranges.back().end() == a.offset) ranges.back().length += a.length;
        else ranges.push_back(a);
    }
    size_t first = 0;   // the first audio range that may still meet the current step (the sources ascend, so it only moves forward)
    for (size_t i = 0; i < plan.steps.size(); ++i) {
        const Step& s = plan.steps[i];
        const uint64_t begin = s.source.offset;
        const uint64_t end = s.source.end();
        while (first < ranges.size() && ranges[first].end() <= begin) ++first;
        for (size_t j = first; j < ranges.size() && ranges[j].offset < end; ++j) {
            const ByteRange& a = ranges[j];
            if (s.source.length == 0) {
                if (a.offset < begin && begin < a.end()) bug("an insertion inside an audio range (at " + std::to_string(begin) + ")", i);
            } else if (s.kind != StepKind::Copy) {
                bug(std::string("the ") + (s.kind == StepKind::Emit ? "Emit" : "Removed") + " step touches the audio range at " + std::to_string(a.offset), i);
            }
        }
    }
}

void check_arithmetic(const WritePlan& plan) {
    uint64_t total = 0, changed = 0;
    for (const Step& s : plan.steps) {
        const uint64_t emitted = s.kind == StepKind::Emit ? uint64_t{s.bytes.size()} : 0;
        const uint64_t copied = s.kind == StepKind::Copy ? s.source.length : 0;
        if (!checked_add(total, copied, total) || !checked_add(total, emitted, total)) too_big("the new size of the plan does not fit 64 bits");
        if (!checked_add(changed, emitted, changed)) too_big("the changed bytes of the plan do not fit 64 bits");
    }
    if (total != plan.new_size() || changed != plan.changed_bytes()) bug("new_size() or changed_bytes() of the plan differ from the verifier's sums");
}

bool is_id3v2_tag_emit(const Step& s) { return s.kind == StepKind::Emit && is_id3v2_tag_bytes(s.bytes); }

// Rule 3 (concept 6.2): every patch lies inside one Emit of RangeKind ContainerMeta, patches of one step do not overlap, the value fits its width, and
// the value is the length of its steps in the new file, recomputed here from the steps (never the planner's arithmetic).
void check_patches(const WritePlan& plan) {
    for (size_t i = 0; i < plan.patches.size(); ++i) {
        const PatchField& p = plan.patches[i];
        const std::string name = "patch " + std::to_string(i) + " (" + p.what + "): ";
        if (p.step >= plan.steps.size()) bug(name + "its step does not exist");
        const Step& s = plan.steps[p.step];
        if (s.kind != StepKind::Emit) bug(name + "it lies in a step that is not an Emit");
        if (s.range != RangeKind::ContainerMeta) bug(name + "it lies in an Emit that is not ContainerMeta");
        if (p.width != 4 && p.width != 8) bug(name + "a width of " + std::to_string(p.width));
        if (p.at > s.bytes.size() || s.bytes.size() - p.at < p.width) bug(name + "it does not lie inside the bytes of its Emit");
        for (size_t j = 0; j < i; ++j) {
            const PatchField& q = plan.patches[j];
            if (q.step == p.step && q.at < p.at + p.width && p.at < q.at + q.width) bug(name + "it overlaps patch " + std::to_string(j));
        }
        if (p.width == 4 && p.value > 0xFFFFFFFFull) too_big(name + "the value " + std::to_string(p.value) + " does not fit 32 bits");
        if (p.from_step > p.to_step || p.to_step > plan.steps.size()) bug(name + "its range of steps is not valid");
        uint64_t length = 0;
        for (size_t k = p.from_step; k < p.to_step; ++k)
            if (!checked_add(length, new_length(plan.steps[k]), length)) too_big(name + "the length overflows 64 bits");
        if (length < p.skip) bug(name + "it skips more bytes than its steps hold");
        if (p.value != length - p.skip)
            bug(name + "the value " + std::to_string(p.value) + " is not the length " + std::to_string(length - p.skip) + " of its steps");
    }
}

void check_limits(const WritePlan& plan, const Limits& limits) {
    uint64_t bound = 0;
    if (!checked_add(limits.max_tag_size, uint64_t{4096}, bound)) bound = UINT64_MAX;
    for (size_t i = 0; i < plan.steps.size(); ++i) {
        const Step& s = plan.steps[i];
        if (s.kind != StepKind::Emit) continue;
        const uint64_t size = s.bytes.size();
        if (s.bytes.size() >= 4 && s.bytes.size() < kId3HeaderSize && s.bytes[0] == std::byte{'I'} && s.bytes[1] == std::byte{'D'} &&
            s.bytes[2] == std::byte{'3'} && static_cast<uint8_t>(s.bytes[3]) >= 2 && static_cast<uint8_t>(s.bytes[3]) <= 4)
            bug("an ID3v2 tag shorter than its header", i);   // is_id3v2_tag_bytes wants the 10 bytes; the chunk header "ID3 " has a blank as fourth byte
        if (is_id3v2_tag_emit(s)) {
            check_id3v2_emit_size(size, limits);
            uint64_t declared = 0;
            for (size_t k = 6; k < 10; ++k) {
                const uint8_t b = static_cast<uint8_t>(s.bytes[k]);
                if (b & 0x80) bug("the ID3v2 size field is not synchsafe", i);
                declared = (declared << 7) | b;
            }
            const bool footer = s.bytes[3] == std::byte{4} && (s.bytes[5] & std::byte{0x10}) != std::byte{0};   // a tag at the end of the file
            if (footer && (size < 2 * kId3HeaderSize || s.bytes.end()[-10] != std::byte{'3'} || s.bytes.end()[-9] != std::byte{'D'} || s.bytes.end()[-8] != std::byte{'I'} ||
                           !std::equal(s.bytes.begin() + 3, s.bytes.begin() + 10, s.bytes.end() - 7)))
                bug("the footer of an ID3v2 tag is not a copy of its header", i);
            if (declared + kId3HeaderSize * (footer ? 2 : 1) != size) bug("the synchsafe size " + std::to_string(declared) + " does not match the tag length " + std::to_string(size), i);
        }
        if (size > bound) too_big("step " + std::to_string(i) + ": an Emit of " + std::to_string(size) + " bytes is above max_tag_size + 4096");
    }
}

}  // namespace

void check_id3v2_emit_size(uint64_t total_size, const Limits& limits) {
    if (total_size > kSynchsafeMax + kId3HeaderSize)
        too_big("the ID3v2 tag of " + std::to_string(total_size) + " bytes is above the synchsafe limit of 2^28 - 1");
    if (total_size > limits.max_tag_size)
        too_big("the ID3v2 tag of " + std::to_string(total_size) + " bytes is above max_tag_size " + std::to_string(limits.max_tag_size));
}

void verify_plan(const WritePlan& plan, const FileModel& model, const AudioRanges& audio, const Limits& limits) {
    if (audio.in_sample_order) {   // MP4: what the plan does to a byte does not depend on the order in which it is played
        AudioRanges sorted;
        sorted.ranges = audio.ranges;
        sorted.exact = audio.exact;
        std::sort(sorted.ranges.begin(), sorted.ranges.end(), [](const ByteRange& a, const ByteRange& b) { return a.offset < b.offset; });
        verify_plan(plan, model, sorted, limits);
        return;
    }
    check_audio_argument(plan, audio);
    check_shapes(plan);
    check_coverage(plan);
    check_audio_containment(plan, audio);
    check_arithmetic(plan);
    check_patches(plan);
    check_limits(plan, limits);
    if (plan.mode == PlanMode::InPlace && !plan.in_place_capable()) bug("the plan claims InPlace but is not in-place capable");
}

}  // namespace ag4
