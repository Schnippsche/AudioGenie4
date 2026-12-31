/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Compiled as C11 with warnings as errors: the public header must stay valid C (bindings and C callers include it). */
#include <ag4/ag4.h>

int ag4_c_header_check(void) {
    ag4_status s = AG4_NOT_FOUND;
    ag4_error_info info;
    ag4_capabilities_info caps;
    ag4_error *err = 0;
    ag4_file *fh = 0;
    ag4_call_options co;
    ag4_progress_fn pf = 0;
    ag4_io io;
    ag4_config *cfg = 0;
    ag4_log_fn fn = 0;
    int32_t opt = AG4_OPT_MAX_TAG_SIZE + AG4_LINKS_ANY + AG4_LOG_DEBUG;
    info.struct_size = (int32_t)sizeof info;
    caps.struct_size = (int32_t)sizeof caps;
    io.struct_size = (int32_t)sizeof io;
    io.user = 0;
    io.size = 0;
    io.read_at = 0;
    io.extension_hint = 0;
    (void)io.user;
    co.struct_size = (int32_t)sizeof co;
    co.config = 0;
    co.io = 0;
    co.progress = pf;
    co.user = 0;
    (void)co.user;
    (void)ag4_close(fh);
    ag4_error_free(err);
    (void)fn;
    (void)ag4_config_free(cfg);
    return (AG4_FAILED(s) && info.struct_size == 24 && caps.struct_size == 16 && ag4_abi_version() == 1 && opt == 107) ? 0 : 1;
}
