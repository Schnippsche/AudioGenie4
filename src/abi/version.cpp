// SPDX-License-Identifier: LGPL-2.1-or-later
#include "abi/layout_checks.hpp"

#include <ag4/ag4.h>

#if !defined(AG4_VERSION_MAJOR) || !defined(AG4_VERSION_MINOR) || !defined(AG4_VERSION_PATCH) || !defined(AG4_ABI_VERSION)
#error "AG4_VERSION_* and AG4_ABI_VERSION must be defined by the build"
#endif

extern "C" {

int32_t AG4_CALL ag4_version(void) {
    return AG4_VERSION_MAJOR * 10000 + AG4_VERSION_MINOR * 100 + AG4_VERSION_PATCH;
}

int32_t AG4_CALL ag4_abi_version(void) {
    return AG4_ABI_VERSION;
}

ag4_status AG4_CALL ag4_capabilities(ag4_capabilities_info* out) {
    if (!out || out->struct_size < static_cast<int32_t>(sizeof(ag4_capabilities_info))) return AG4_INVALID_ARGUMENT;
    int32_t flags = 0;
#if defined(__linux__)
    flags |= AG4_CAP_OFD_LOCKS;
#endif
    out->flags = flags;
    out->formats = AG4_CAP_FORMAT_MPEG_AUDIO | AG4_CAP_FORMAT_WAV | AG4_CAP_FORMAT_RF64 | AG4_CAP_FORMAT_RIFX | AG4_CAP_FORMAT_AIFF |
                   AG4_CAP_FORMAT_BW64 | AG4_CAP_FORMAT_FLAC | AG4_CAP_FORMAT_MP4 | AG4_CAP_FORMAT_ASF |
                   AG4_CAP_FORMAT_MONKEYS_AUDIO | AG4_CAP_FORMAT_WAVPACK | AG4_CAP_FORMAT_OGG | AG4_CAP_FORMAT_AAC |
                   AG4_CAP_FORMAT_TTA | AG4_CAP_FORMAT_MUSEPACK;
    out->reserved = 0;
    return AG4_OK;
}

}  // extern "C"
