// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "io/identity.hpp"
#include "io/source.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace {

std::vector<std::byte> numbers(size_t n) {
    std::vector<std::byte> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = static_cast<std::byte>((i * 7 + (i >> 8)) & 0xFF);
    return v;
}

}  // namespace

TEST_CASE("the content sample is XXH3-64 of the head followed by the tail, as xxhsum computes it") {
    // The values are those of `xxhsum -H3` (xxHash 0.8.3, the version of third_party/xxhash) over the bytes the sample covers: the file itself up to
    // 32 KiB, else its first and its last 16 KiB one after the other.  numbers(n) is the pattern above.
    const auto sample_of = [](const std::vector<std::byte>& file) {
        const ag4::MemorySource mem(file);
        return ag4::read_content_sample(mem);
    };
    CHECK(sample_of({}) == 0x2d06800538d394c2ull);   // also the published XXH3-64 of the empty input
    CHECK(sample_of(numbers(1)) == 0xc44bdff4074eecdbull);
    CHECK(sample_of(numbers(100)) == 0x6dbb812cf19d012eull);
    CHECK(sample_of(numbers(16384)) == 0xab2733e104980c24ull);
    CHECK(sample_of(numbers(32768)) == 0x2a7650be0fab82e9ull);   // exactly twice the sample: the whole file
    CHECK(sample_of(numbers(32769)) == 0xc35d1e676c61f243ull);   // one byte more: the first and the last 16 KiB
    CHECK(sample_of(numbers(40000)) == 0xabb892f3d5bd3364ull);
    CHECK(sample_of(numbers(100000)) == 0x37a569a2322751acull);
}

TEST_CASE("the content sample from the bytes in hand equals the one read from the source") {
    const auto file = numbers(40000);
    const ag4::MemorySource mem(file);
    const std::span<const std::byte> all(file);
    CHECK(ag4::content_sample(all.first(ag4::kSampleBytes), all.last(ag4::kSampleBytes)) == ag4::read_content_sample(mem));
    const auto small = numbers(100);
    const ag4::MemorySource small_mem(small);
    CHECK(ag4::content_sample(small, {}) == ag4::read_content_sample(small_mem));   // a file up to 32 KiB is all head
    // a different byte in the head, or in the tail, or one byte moved between them, changes the sample
    auto changed = file;
    changed[5] ^= std::byte{1};
    CHECK(ag4::read_content_sample(ag4::MemorySource(changed)) != ag4::read_content_sample(mem));
    changed = file;
    changed[file.size() - 5] ^= std::byte{1};
    CHECK(ag4::read_content_sample(ag4::MemorySource(changed)) != ag4::read_content_sample(mem));
    changed = file;
    changed[20000] ^= std::byte{1};   // between the head and the tail: not part of the sample (a known limit, concept 4.4)
    CHECK(ag4::read_content_sample(ag4::MemorySource(changed)) == ag4::read_content_sample(mem));
}

TEST_CASE("sample_ranges: head and tail never overlap and cover small files completely") {
    const uint64_t K = ag4::kSampleBytes;
    CHECK(K == 16384);
    const auto check = [&](uint64_t size, uint64_t head, uint64_t tail_off, uint64_t tail_len) {
        INFO("size " << size);
        const ag4::SampleRanges r = ag4::sample_ranges(size);
        CHECK(r.head_length == head);
        CHECK(r.tail_offset == tail_off);
        CHECK(r.tail_length == tail_len);
    };
    check(0, 0, 0, 0);
    check(1, 1, 1, 0);
    check(K, K, K, 0);
    check(K + 1, K, K, 1);
    check(2 * K, K, K, K);
    check(2 * K + 1, K, K + 1, K);
    check(1ull << 20, K, (1ull << 20) - K, K);
    check(5ull << 30, K, (5ull << 30) - K, K);
}

TEST_CASE("content_sample depends on head and tail bytes, not on anything else") {
    const auto a = numbers(40000);
    auto b = a;
    const ag4::MemorySource sa(a);
    const uint64_t base = ag4::read_content_sample(sa);

    // a byte in the middle (outside head and tail) is not sampled
    b[20000] = static_cast<std::byte>(~static_cast<unsigned>(b[20000]));
    CHECK(ag4::read_content_sample(ag4::MemorySource(b)) == base);

    // a byte in the head and a byte in the tail are
    b = a;
    b[100] = static_cast<std::byte>(~static_cast<unsigned>(b[100]));
    CHECK(ag4::read_content_sample(ag4::MemorySource(b)) != base);
    b = a;
    b[39999] = static_cast<std::byte>(~static_cast<unsigned>(b[39999]));
    CHECK(ag4::read_content_sample(ag4::MemorySource(b)) != base);

    // computing it from the cached head and tail gives the same value as reading it
    const ag4::SampleRanges r = ag4::sample_ranges(a.size());
    const std::span<const std::byte> head(a.data(), static_cast<size_t>(r.head_length));
    const std::span<const std::byte> tail(a.data() + r.tail_offset, static_cast<size_t>(r.tail_length));
    CHECK(ag4::content_sample(head, tail) == base);
}

TEST_CASE("read_content_sample: reads at most two ranges") {
    const auto data = numbers(100000);
    const ag4::MemorySource mem(data);
    ag4::CountingSource src(mem);
    (void)ag4::read_content_sample(src);
    CHECK(src.calls() == 2);
    CHECK(src.bytes() == 2 * ag4::kSampleBytes);

    const auto small = numbers(100);
    const ag4::MemorySource small_mem(small);
    ag4::CountingSource small_src(small_mem);
    (void)ag4::read_content_sample(small_src);
    CHECK(small_src.calls() == 1);  // the whole file is the head, the tail is empty
    CHECK(small_src.bytes() == 100);

    const ag4::MemorySource empty{std::span<const std::byte>()};
    CHECK(ag4::read_content_sample(empty) == ag4::content_sample({}, {}));
}

TEST_CASE("identity_difference names the first differing part, in a fixed order") {
    ag4::Identity a;
    a.stat = {.volume = 1, .id_low = 2, .id_high = 3, .size = 4, .change_time = 5, .modification_time = 6, .link_count = 1};
    a.sample = 7;
    CHECK(ag4::identity_difference(a, a).empty());

    const auto with = [&](auto&& change) {
        ag4::Identity b = a;
        change(b);
        return ag4::identity_difference(a, b);
    };
    CHECK(with([](ag4::Identity& b) { b.stat.volume = 9; }) == "file identity");
    CHECK(with([](ag4::Identity& b) { b.stat.id_low = 9; }) == "file identity");
    CHECK(with([](ag4::Identity& b) { b.stat.id_high = 9; }) == "file identity");
    CHECK(with([](ag4::Identity& b) { b.stat.size = 9; }) == "size");
    CHECK(with([](ag4::Identity& b) { b.stat.change_time = 9; }) == "change time");
    CHECK(with([](ag4::Identity& b) { b.stat.modification_time = 9; }) == "modification time");
    CHECK(with([](ag4::Identity& b) { b.sample = 9; }) == "content");
    CHECK(with([](ag4::Identity& b) { b.stat.link_count = 5; }).empty());  // not compared
    // several differences: the first in the order wins
    CHECK(with([](ag4::Identity& b) { b.stat.size = 9; b.sample = 9; b.stat.volume = 9; }) == "file identity");
    CHECK(with([](ag4::Identity& b) { b.sample = 9; b.stat.modification_time = 9; }) == "modification time");
}
