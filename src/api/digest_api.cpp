// SPDX-License-Identifier: LGPL-2.1-or-later
// ag4_audio_digest (concept 8 and 10.2).
#include "abi/guard.hpp"
#include "digest/digest.hpp"
#include "digest/hashes.hpp"
#include "session/call_context.hpp"
#include "session/file.hpp"

#include <ag4/ag4.h>

#include <cstring>

extern "C" {

ag4_status AG4_CALL ag4_audio_digest(const ag4_file* file, int32_t algorithm, const ag4_call_options* options, uint8_t* out, int32_t out_size,
                                     int32_t* scheme, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        ag4::CallContext context(options);   // checks struct_size
        return ag4::with_shared(*file, [&](const ag4_file& f) -> ag4_status {
            int32_t chosen = algorithm;
            if (chosen == AG4_DIGEST_FROM_CONFIG)
                chosen = static_cast<int32_t>((options && options->config ? context.config() : f.config).get_int(AG4_OPT_DIGEST_ALGORITHM));
            if (chosen < AG4_DIGEST_MD5 || chosen > AG4_DIGEST_XXHASH3_128)
                throw ag4::Failure(AG4_INVALID_ARGUMENT, "the algorithm is not one of AG4_DIGEST_*");
            const auto a = static_cast<ag4::DigestAlgorithm>(chosen);
            const size_t size = ag4::make_hasher(a)->size();
            if (!out || out_size < static_cast<int32_t>(size)) return AG4_BUFFER_TOO_SMALL;
            const std::vector<std::byte> digest = ag4::audio_digest(f, a, context);
            std::memcpy(out, digest.data(), digest.size());
            if (scheme) *scheme = ag4::kDigestScheme;
            return AG4_OK;
        });
    });
}

}  // extern "C"
