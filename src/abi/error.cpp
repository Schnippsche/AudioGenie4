// SPDX-License-Identifier: LGPL-2.1-or-later
#include "abi/error.hpp"

#include "abi/layout_checks.hpp"
#include "abi/strings.hpp"

extern "C" {

ag4_status AG4_CALL ag4_error_get(const ag4_error* e, ag4_error_info* out) {
    if (!e || !out || out->struct_size < static_cast<int32_t>(sizeof(ag4_error_info))) return AG4_INVALID_ARGUMENT;
    out->status = e->status;
    out->file_position = e->file_position;
    out->warning_count = static_cast<int32_t>(e->warnings.size());
    out->reserved = 0;
    return AG4_OK;
}

ag4_status AG4_CALL ag4_error_message(const ag4_error* e, char* buf, int32_t buf_size, int32_t* needed) {
    if (!e) return AG4_INVALID_ARGUMENT;
    return ag4::copy_out(e->message, buf, buf_size, needed);
}

ag4_status AG4_CALL ag4_error_structure_path(const ag4_error* e, char* buf, int32_t buf_size, int32_t* needed) {
    if (!e) return AG4_INVALID_ARGUMENT;
    return ag4::copy_out(e->structure_path, buf, buf_size, needed);
}

ag4_status AG4_CALL ag4_error_warning(const ag4_error* e, int32_t index, char* buf, int32_t buf_size, int32_t* needed) {
    if (!e || index < 0 || static_cast<size_t>(index) >= e->warnings.size()) return AG4_INVALID_ARGUMENT;
    return ag4::copy_out(e->warnings[static_cast<size_t>(index)], buf, buf_size, needed);
}

void AG4_CALL ag4_error_free(ag4_error* e) {
    delete e;
}

}  // extern "C"
