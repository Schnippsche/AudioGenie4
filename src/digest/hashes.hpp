// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The hash functions of the audio digest (concept 8, DigestAlgorithm): MD5 (RFC 1321), SHA-256 (FIPS 180-4) and XXH3-128 (xxHash 0.8.3,
// third_party/xxhash).  Each takes its input in pieces of any size; finish() gives the value in the byte order of its specification (XXH3-128:
// the canonical form, high 64 bits first, big-endian).

#include "core/enums.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace ag4 {

class Hasher {
public:
    virtual ~Hasher() = default;
    virtual void update(std::span<const std::byte> data) = 0;
    virtual std::vector<std::byte> finish() = 0;   // once; the hasher is used up then
    virtual size_t size() const noexcept = 0;      // bytes of the value
};

class Md5 final : public Hasher {
public:
    Md5();
    void update(std::span<const std::byte> data) override;
    std::vector<std::byte> finish() override;
    size_t size() const noexcept override { return 16; }

private:
    void block(const std::byte* p);
    std::array<uint32_t, 4> state_;
    std::array<std::byte, 64> buffer_{};
    size_t buffered_ = 0;
    uint64_t length_ = 0;
};

class Sha256 final : public Hasher {
public:
    Sha256();
    void update(std::span<const std::byte> data) override;
    std::vector<std::byte> finish() override;
    size_t size() const noexcept override { return 32; }

private:
    void block(const std::byte* p);
    std::array<uint32_t, 8> state_;
    std::array<std::byte, 64> buffer_{};
    size_t buffered_ = 0;
    uint64_t length_ = 0;
};

class Xxh3_128 final : public Hasher {
public:
    Xxh3_128();
    ~Xxh3_128() override;
    Xxh3_128(const Xxh3_128&) = delete;
    Xxh3_128& operator=(const Xxh3_128&) = delete;
    void update(std::span<const std::byte> data) override;
    std::vector<std::byte> finish() override;
    size_t size() const noexcept override { return 16; }

private:
    void* state_;   // XXH3_state_t, allocated aligned by xxHash
};

// Failure(InvalidArgument) for DigestAlgorithm::FromConfig or a value outside the enum.
std::unique_ptr<Hasher> make_hasher(DigestAlgorithm algorithm);

}  // namespace ag4
