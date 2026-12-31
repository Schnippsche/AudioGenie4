// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The batch analysis behind ag4_batch_analyze (concept 4.5): the paths are analyzed by worker threads that take the next path from an atomic
// index; the calling thread waits, reports progress after every finished file and stops the batch when the application asks for it.  Every
// callback runs on the calling thread (concept 4.2): the workers never call into the application.

#include "session/file.hpp"

#include <ag4/ag4.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace ag4 {

class CallContext;

struct BatchResult {
    std::unique_ptr<ag4_file> file;   // null unless status is AG4_OK
    ag4_status status = AG4_CANCELLED;
};

struct BatchOutcome {
    std::vector<BatchResult> results;   // in the order of the paths
    bool cancelled = false;
};

// Analyzes paths[0..count) with `threads` workers (0: the number of cores; never more than count).  Progress is (files finished, count),
// first (0, count).  A Failure(Cancelled) of the context stops the batch: the files that were finished keep their results, the others are
// AG4_CANCELLED.  A null path is AG4_INVALID_ARGUMENT at its index (make_source_spec).  CancelAfterMs is checked at every
// progress point, after a file; a file that is being analyzed is finished first.
BatchOutcome run_batch(const char* const* paths, int32_t count, int32_t threads, CallContext& context);

}  // namespace ag4
