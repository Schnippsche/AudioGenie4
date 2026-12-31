// SPDX-License-Identifier: LGPL-2.1-or-later
#include "abi/guard.hpp"
#include "ag4/ag4.h"
#include "io/artifacts.hpp"
#include "io/native_vfs.hpp"
#include "session/call_context.hpp"

extern "C" {

ag4_status AG4_CALL ag4_recover(const char* directory_utf8, const ag4_call_options* options, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!directory_utf8) throw ag4::Failure(AG4_INVALID_ARGUMENT, "directory is null");
        ag4::CallContext context(options);  // checks struct_size
        auto vfs = ag4::make_native_vfs();
        const ag4::RecoverReport report = ag4::recover_directory(*vfs, directory_utf8);
        if (report.kept.empty()) return AG4_OK;
        return ag4::report_warnings(err, report.kept);
    });
}

}  // extern "C"
