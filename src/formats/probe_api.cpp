// SPDX-License-Identifier: LGPL-2.1-or-later
#include "abi/guard.hpp"
#include "ag4/ag4.h"
#include "formats/probe.hpp"
#include "io/callback_source.hpp"
#include "io/file_source.hpp"
#include "session/call_context.hpp"

extern "C" {

ag4_status AG4_CALL ag4_probe(const char* path_utf8, const ag4_call_options* options, ag4_identity* out, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!out || out->struct_size < static_cast<int32_t>(sizeof(ag4_identity)))
            throw ag4::Failure(AG4_INVALID_ARGUMENT, "out is null or its struct_size is too small");
        const ag4::CallContext context(options);  // checks struct_size
        const ag4::Limits limits = context.config().limits();
        ag4::FormatInfo f;
        if (const ag4_io* io = context.io()) {
            const ag4::CallbackSource source(*io);
            f = ag4::probe(source, source.extension_hint(), limits);
        } else {
            if (!path_utf8) throw ag4::Failure(AG4_INVALID_ARGUMENT, "path is null and there is no custom I/O");
            const auto file = ag4::FileSource::open(path_utf8);
            f = ag4::probe(*file, ag4::extension_of(path_utf8), limits);
        }
        const int32_t size = out->struct_size;
        *out = ag4_identity{};
        out->struct_size = size;
        out->container = static_cast<int32_t>(f.container);
        out->codec = static_cast<int32_t>(f.codec);
        out->confidence = f.confidence;
        out->raw_codec_id = static_cast<int32_t>(f.raw_codec_id);
        out->version = f.version;
        out->layer = f.layer;
        out->profile = f.profile;
        return AG4_OK;
    });
}

}  // extern "C"
