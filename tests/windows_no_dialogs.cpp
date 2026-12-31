// SPDX-License-Identifier: LGPL-2.1-or-later
// A test process must never wait for a person: without this, a failed assertion of the C++ runtime (an empty optional that is dereferenced, an
// out-of-range index) opens the "Microsoft Visual C++ Runtime Library" dialog (Abort, Retry, Ignore) and the run hangs until someone clicks.
// With it the process ends at once with a non-zero exit code and the test run reports a failure.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <crtdbg.h>
#include <cstdlib>
#include <initializer_list>

namespace {

struct NoDialogs {
    NoDialogs() {
        _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#ifdef _DEBUG
        for (const int type : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
            _CrtSetReportMode(type, _CRTDBG_MODE_FILE);
            _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
        }
#endif
    }
} no_dialogs;

}  // namespace
#endif
