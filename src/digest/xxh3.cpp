// SPDX-License-Identifier: LGPL-2.1-or-later
// XXH3-128 of xxHash 0.8.3 (third_party/xxhash, a system include: its own code is not held to the warnings of the project).
#include "digest/hashes.hpp"

#include "abi/guard.hpp"

#define XXH_INLINE_ALL
#include <xxhash.h>

namespace ag4 {

Xxh3_128::Xxh3_128() : state_(XXH3_createState()) {
    if (!state_) throw Failure(AG4_OUT_OF_MEMORY, "XXH3_createState failed");
    XXH3_128bits_reset(static_cast<XXH3_state_t*>(state_));
}

Xxh3_128::~Xxh3_128() { XXH3_freeState(static_cast<XXH3_state_t*>(state_)); }

void Xxh3_128::update(std::span<const std::byte> data) {
    XXH3_128bits_update(static_cast<XXH3_state_t*>(state_), data.data(), data.size());
}

std::vector<std::byte> Xxh3_128::finish() {
    XXH128_canonical_t canonical;
    XXH128_canonicalFromHash(&canonical, XXH3_128bits_digest(static_cast<XXH3_state_t*>(state_)));
    std::vector<std::byte> out(sizeof canonical.digest);
    for (size_t i = 0; i < out.size(); ++i) out[i] = static_cast<std::byte>(canonical.digest[i]);
    return out;
}

}  // namespace ag4
