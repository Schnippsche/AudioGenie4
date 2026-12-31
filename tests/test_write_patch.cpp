// SPDX-License-Identifier: LGPL-2.1-or-later
// M4 WAV Task 1: PatchField (concept 6.1, verifier rule 3) and the recognition of an ID3v2 tag Emit.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "support/write_checks.hpp"
#include "write/plan.hpp"
#include "write/verify_plan.hpp"

#include <string>

using namespace ag4;
using writecheck::Bytes;

namespace {

// The bytes of a string with embedded NULs: the length is given by the caller, never by a terminator.
Bytes text(const std::string& s) {
    Bytes b;
    for (char c : s) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    return b;
}

// A "form" of 12 header bytes (emitted) and 20 copied bytes; the size field at 4 measures from byte 8 of the header to the end.
WritePlan form_plan(uint64_t value) {
    WritePlan p;
    p.old_size = 32;
    p.steps.push_back(emit_step({0, 12}, RangeKind::ContainerMeta, text(std::string("RIFF\0\0\0\0WAVE", 12))));
    p.steps.push_back(copy_step({12, 20}, RangeKind::Opaque));
    p.patches.push_back(PatchField{0, 4, 4, Endian::Little, value, 0, 2, 8, "the RIFF size"});
    return p;
}

AudioRanges no_audio() {
    AudioRanges a;
    a.exact = true;
    return a;
}

ag4_status status_of(const WritePlan& p) {
    try {
        verify_plan(p, FileModel{}, no_audio(), Limits());
        return AG4_OK;
    } catch (const Failure& f) {
        return f.status();
    }
}

}  // namespace

TEST_CASE("patch: the value is the length of its steps less skip; apply_patches writes it in the byte order of the patch", "[patch]") {
    const WritePlan p = form_plan(24);   // 4 + 20
    CHECK(status_of(p) == AG4_OK);
    const WritePlan a = apply_patches(p);
    CHECK(a.patches.empty());
    CHECK(a.steps[0].bytes[4] == std::byte{24});
    CHECK(a.steps[0].bytes[5] == std::byte{0});
    WritePlan big = form_plan(24);
    big.patches[0].endian = Endian::Big;
    CHECK(apply_patches(big).steps[0].bytes[7] == std::byte{24});
    CHECK(apply_patches(big).steps[0].bytes[4] == std::byte{0});
}

TEST_CASE("patch: the verifier recomputes the value and refuses a wrong one, a wrong step, width or range", "[patch]") {
    CHECK(status_of(form_plan(23)) == AG4_INTERNAL);   // not the length of the steps
    WritePlan copy_target = form_plan(24);
    copy_target.patches[0].step = 1;                    // a Copy step: patches live in Emit bytes only
    CHECK(status_of(copy_target) == AG4_INTERNAL);
    WritePlan wrong_kind = form_plan(24);
    wrong_kind.steps[0].range = RangeKind::Tag;         // only ContainerMeta holds sizes
    CHECK(status_of(wrong_kind) == AG4_INTERNAL);
    WritePlan width3 = form_plan(24);
    width3.patches[0].width = 3;
    CHECK(status_of(width3) == AG4_INTERNAL);
    WritePlan outside = form_plan(24);
    outside.patches[0].at = 10;                         // 10 + 4 > 12 bytes of the Emit
    CHECK(status_of(outside) == AG4_INTERNAL);
    WritePlan backwards = form_plan(24);
    backwards.patches[0].from_step = 2;
    backwards.patches[0].to_step = 1;
    CHECK(status_of(backwards) == AG4_INTERNAL);
    WritePlan overlap = form_plan(24);
    overlap.patches.push_back(PatchField{0, 6, 4, Endian::Little, 24, 0, 2, 8, "overlap"});
    CHECK(status_of(overlap) == AG4_INTERNAL);
}

TEST_CASE("patch: a value above its width is LimitExceeded; a plan with a patch is never in place", "[patch]") {
    WritePlan p;
    p.old_size = 12;
    p.steps.push_back(emit_step({0, 12}, RangeKind::ContainerMeta, text(std::string("RIFF\0\0\0\0WAVE", 12))));
    p.patches.push_back(PatchField{0, 4, 4, Endian::Little, uint64_t{1} << 32, 0, 1, 0, "the RIFF size"});
    // the value equals the length only by construction of a huge plan, so the check of the width must come first:
    CHECK(status_of(p) == AG4_LIMIT_EXCEEDED);
    WritePlan q = form_plan(24);
    CHECK_FALSE(q.in_place_capable());
    q.mode = PlanMode::InPlace;
    CHECK(status_of(q) == AG4_INTERNAL);
}

TEST_CASE("patch: an Emit that begins with the chunk header 'ID3 ' is no ID3v2 tag; a real tag still is", "[patch]") {
    CHECK_FALSE(is_id3v2_tag_bytes(text(std::string("ID3 \x14\0\0\0", 8))));
    CHECK_FALSE(is_id3v2_tag_bytes(text(std::string("ID3 \x14\0\0\0ID3\x03\0\0\0\0\0\0", 18))));
    CHECK(is_id3v2_tag_bytes(text(std::string("ID3\x03\0\0\0\0\0\0", 10))));
    WritePlan p;
    p.old_size = 8;
    p.steps.push_back(emit_step({0, 8}, RangeKind::ContainerMeta, text(std::string("ID3 \0\0\0\0", 8))));
    CHECK(status_of(p) == AG4_OK);   // before the fix: Internal ("the ID3v2 size field is not synchsafe" or "shorter than its header")
}

TEST_CASE("patch: writecheck::apply_plan applies the patches", "[patch]") {
    const Bytes original(32, std::byte{7});
    const Bytes out = writecheck::apply_plan(form_plan(24), original);
    REQUIRE(out.size() == 32);
    CHECK(out[4] == std::byte{24});
    CHECK(out[12] == std::byte{7});
}

TEST_CASE("patch: a plan without patches is used as it is, without a copy of its Emit buffers; a plan with patches is patched in a copy", "[patch]") {
    WritePlan plain;
    plain.old_size = 12;
    plain.steps.push_back(emit_step({0, 12}, RangeKind::ContainerMeta, text(std::string("RIFF\0\0\0\0WAVE", 12))));
    WritePlan storage;
    const WritePlan& same = with_patches_applied(plain, storage);
    CHECK(&same == &plain);
    CHECK(storage.steps.empty());   // nothing was copied into the storage

    const WritePlan p = form_plan(24);
    WritePlan patched;
    const WritePlan& changed = with_patches_applied(p, patched);
    CHECK(&changed == &patched);
    CHECK(changed.patches.empty());
    CHECK(changed.steps[0].bytes[4] == std::byte{24});
    CHECK(p.steps[0].bytes[4] == std::byte{0});   // the original is not touched
}
