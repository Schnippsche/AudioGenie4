// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Step 6 (plan 2026-11-14-set-field-as-client.md, 6e): the fixed vectors of the general fields.  tests/data/set_field/<name>.txt holds one line per seeded case
// of tests/test_set_field_vectors.cpp: a fingerprint of the input, a fingerprint of the outcome (the plan with its steps, bytes, reasons, patches, mode and
// messages; or the status, message and position of the refusal) and the outcome in words.  The files were written once, by the frozen field path of commit
// 810ddd6 (with the listed differences of 6b and 6d applied), before that copy was deleted; the library never wrote them.  Since 2026-12-29 18 of the
// 15,000 lines are new: the cases that remove Date and then set Year (the owner: the year is written).  A line that no longer matches is a
// change of what ag4_set_field writes: it needs a decision of the owner, not a new file.
//
// With AG4_SET_FIELD_VECTORS_OUT set to a directory the test writes the lines it computed there, for the comparison of an intended change.

#include "abi/guard.hpp"
#include "support/matrix.hpp"
#include "write/plan.hpp"

#include <ag4/ag4.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace testsupport {

// What a planner gave: the plan, or the failure.
struct PlanOutcome {
    std::optional<ag4::WritePlan> plan{};
    ag4_status status = AG4_OK;
    std::string message{};
    int64_t position = -1;
};

template <class F>
PlanOutcome plan_outcome(F&& planner) {
    PlanOutcome o;
    try {
        o.plan = planner();
    } catch (const ag4::Failure& f) {
        o.status = f.status();
        o.message = f.what();
        o.position = f.position();
    }
    return o;
}

// FNV-1a with 64 bits (offset basis 0xcbf29ce484222325, prime 0x100000001b3), independent of the library's hashes.  Numbers go in as eight bytes, the lowest
// first, and texts and byte strings with their length in front, so that the fingerprint is the same on every platform and no two fields can run together.
class Fingerprint {
public:
    void number(uint64_t v) {
        for (int i = 0; i < 8; ++i) octet(static_cast<uint8_t>(v >> (8 * i)));
    }
    void text(std::string_view s) {
        number(s.size());
        for (const char c : s) octet(static_cast<uint8_t>(c));
    }
    void bytes(std::span<const std::byte> b) {
        number(b.size());
        for (const std::byte x : b) octet(static_cast<uint8_t>(x));
    }
    std::string hex() const {
        char out[17];
        std::snprintf(out, sizeof out, "%016llx", static_cast<unsigned long long>(h_));
        return out;
    }

private:
    void octet(uint8_t v) { h_ = (h_ ^ v) * 0x100000001b3ull; }
    uint64_t h_ = 0xcbf29ce484222325ull;
};

inline std::string fingerprint(const PlanOutcome& o) {
    Fingerprint f;
    f.number(o.plan ? 1 : 0);
    if (!o.plan) {
        f.number(static_cast<uint64_t>(static_cast<int64_t>(o.status)));
        f.text(o.message);
        f.number(static_cast<uint64_t>(o.position));
        return f.hex();
    }
    const ag4::WritePlan& p = *o.plan;
    f.number(p.old_size);
    f.number(p.mode == ag4::PlanMode::InPlace ? 1 : 2);
    for (const auto* list : {&p.warnings, &p.infos}) {
        f.number(list->size());
        for (const std::string& m : *list) f.text(m);
    }
    f.number(p.steps.size());
    for (const ag4::Step& s : p.steps) {
        f.number(s.kind == ag4::StepKind::Copy ? 1 : s.kind == ag4::StepKind::Emit ? 2 : 3);
        f.number(s.source.offset);
        f.number(s.source.length);
        f.number(static_cast<uint64_t>(s.range));
        f.bytes(s.bytes);
        f.text(s.reason);
    }
    f.number(p.patches.size());
    for (const ag4::PatchField& x : p.patches) {
        for (const uint64_t v : {static_cast<uint64_t>(x.step), static_cast<uint64_t>(x.at), static_cast<uint64_t>(x.width), static_cast<uint64_t>(x.endian),
                                 static_cast<uint64_t>(x.value), static_cast<uint64_t>(x.from_step), static_cast<uint64_t>(x.to_step), static_cast<uint64_t>(x.skip)})
            f.number(v);
        f.text(x.what);
    }
    return f.hex();
}

// The outcome in words, for the reader of a failure: "in-place <steps>", "rebuild <steps>" or the status.
inline std::string outcome_words(const PlanOutcome& o) {
    if (!o.plan) return "refused " + std::to_string(static_cast<int64_t>(o.status));
    return (o.plan->mode == ag4::PlanMode::InPlace ? "in-place " : "rebuild ") + std::to_string(o.plan->steps.size());
}

class PlanVectors {
public:
    explicit PlanVectors(const std::string& name) {
        std::ifstream in(std::string(AG4_TEST_DATA_DIR) + "/set_field/" + name + ".txt", std::ios::binary);
        for (std::string line; std::getline(in, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty()) lines_.push_back(line);
        }
        if (const std::string dir = env_var("AG4_SET_FIELD_VECTORS_OUT"); !dir.empty()) out_.open(dir + "/" + name + ".txt", std::ios::binary);
    }
    size_t size() const noexcept { return lines_.size(); }
    // The recorded line of case `n`, or empty.
    std::string recorded(size_t n) const { return n < lines_.size() ? lines_[n] : std::string(); }
    // The line of a case: `input` is everything the case was drawn as, in words, and `file` its bytes.
    std::string line(std::string_view input, std::span<const std::byte> file, const PlanOutcome& o) {
        Fingerprint in;
        in.text(input);
        in.bytes(file);
        const std::string out = in.hex() + " " + fingerprint(o) + " " + outcome_words(o);
        if (out_.is_open()) out_ << out << "\n";
        return out;
    }

private:
    std::vector<std::string> lines_;
    std::ofstream out_;
};

}  // namespace testsupport
