// SPDX-License-Identifier: LGPL-2.1-or-later
// ag4_batch_analyze (concept 4.5 and 10.2).
#include "abi/guard.hpp"
#include "session/batch.hpp"
#include "session/call_context.hpp"

#include <ag4/ag4.h>

#include <string>

extern "C" {

ag4_status AG4_CALL ag4_batch_analyze(const char* const* paths_utf8, int32_t count, const ag4_call_options* options, ag4_file** files,
                                      ag4_status* statuses, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (count < 0) throw ag4::Failure(AG4_INVALID_ARGUMENT, "count must not be negative");
        if (count > 0 && (!paths_utf8 || !files || !statuses)) throw ag4::Failure(AG4_INVALID_ARGUMENT, "paths, files and statuses must not be null");
        if (options && options->struct_size >= static_cast<int32_t>(sizeof(ag4_call_options)) && options->io)
            throw ag4::Failure(AG4_INVALID_ARGUMENT, "a batch takes paths: options->io must be null");
        ag4::CallContext context(options);   // checks struct_size
        ag4::BatchOutcome out =
            ag4::run_batch(paths_utf8, count, static_cast<int32_t>(context.config().get_int(AG4_OPT_BATCH_THREADS)), context);
        int32_t failed = 0;
        for (int32_t i = 0; i < count; ++i) {
            ag4::BatchResult& r = out.results[static_cast<size_t>(i)];
            files[i] = r.file.release();
            statuses[i] = r.status;
            if (r.status != AG4_OK && r.status != AG4_CANCELLED) ++failed;
        }
        if (out.cancelled) throw ag4::Failure(AG4_CANCELLED, "the batch was cancelled; the files that were finished are in files");
        if (failed > 0)
            return ag4::report_warnings(err, {std::to_string(failed) + " of " + std::to_string(count) + " files could not be analyzed (see statuses)"});
        return AG4_OK;
    });
}

}  // extern "C"
