// SPDX-License-Identifier: LGPL-2.1-or-later
// ag4_get_diagnostics and ag4_get_audio_ranges (concept 10.2).
#include "abi/guard.hpp"
#include "abi/strings.hpp"
#include "session/analyze.hpp"
#include "session/call_context.hpp"
#include "session/file.hpp"

#include <ag4/ag4.h>

#include <string>

namespace {

// The diagnostics of a model as the text of ag4_get_diagnostics, followed by those the computation of the exact audio ranges found, if they were
// computed already (`lazy` may be null).  The count of the entries not kept is the sum of both lists'.
std::string diagnostics_text(const ag4::Diagnostics& d, const ag4::Diagnostics* lazy) {
    using namespace ag4;
    std::string out;
    const auto add = [&](const Diagnostics& list) {
        for (const Diagnostic& e : list.entries()) {
            out += e.severity == Severity::Warning ? "warning" : "info";
            out += '\t';
            out += std::to_string(e.position);
            out += '\t';
            out += e.structure_path;
            out += '\t';
            out += e.text;
            out += '\n';
        }
    };
    add(d);
    size_t dropped = d.dropped();
    if (lazy) {
        add(*lazy);
        dropped += lazy->dropped();
    }
    if (dropped > 0) out += std::to_string(dropped) + " more\n";
    return out;
}

}  // namespace

extern "C" {

ag4_status AG4_CALL ag4_get_diagnostics(const ag4_file* file, char* buf, int32_t buf_size, int32_t* needed, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        return ag4::with_shared(*file, [&](const ag4_file& f) {
            const ag4::AudioRanges* exact = f.exact_ranges.peek();   // M2.6g D3: what the lazy computation found, once it ran
            return ag4::copy_out(diagnostics_text(f.model.diagnostics, exact ? &exact->diagnostics : nullptr), buf, buf_size, needed);
        });
    });
}

ag4_status AG4_CALL ag4_get_audio_ranges(const ag4_file* file, const ag4_call_options* options, int64_t* pairs, int32_t max_pairs,
                                         int32_t* count, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !count) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file and count must not be null");
        if (max_pairs < 0) throw ag4::Failure(AG4_INVALID_ARGUMENT, "max_pairs must not be negative");
        const ag4::CallContext context(options);   // checks struct_size; the ranges do not depend on the configuration (concept 8)
        return ag4::with_shared(*file, [&](const ag4_file& f) -> ag4_status {
            const ag4::AudioRanges& r = ag4::exact_audio_ranges(f);
            if (r.ranges.size() > static_cast<size_t>(INT32_MAX)) throw ag4::Failure(AG4_VALUE_TOO_LARGE, "too many audio ranges");
            *count = static_cast<int32_t>(r.ranges.size());
            if (!pairs) return AG4_OK;
            if (max_pairs < *count) return AG4_BUFFER_TOO_SMALL;
            for (size_t i = 0; i < r.ranges.size(); ++i) {
                pairs[2 * i] = static_cast<int64_t>(r.ranges[i].offset);
                pairs[2 * i + 1] = static_cast<int64_t>(r.ranges[i].length);
            }
            return AG4_OK;
        });
    });
}

}  // extern "C"
