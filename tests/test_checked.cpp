// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"

#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>

namespace {

template <class F>
ag4::Failure failure_of(F&& f) {
    try {
        f();
    } catch (const ag4::Failure& x) {
        return x;
    }
    FAIL("no Failure was thrown");
    throw std::logic_error("unreachable");
}

constexpr uint64_t kMax64 = std::numeric_limits<uint64_t>::max();

}  // namespace

TEST_CASE("checked: the AG3 bug of a 32-bit sum that wraps is caught") {
    // AG3 summed two 32-bit sizes of a WMA picture and wrapped.
    const ag4::checked<uint32_t> sum = ag4::checked<uint32_t>(0xFFFFFFF0u) + 0x20u;
    CHECK_FALSE(sum.ok());
    CHECK(ag4::checked<uint32_t>(0xFFFFFFF0u).value() == 0xFFFFFFF0u);
}

TEST_CASE("checked: an overflow is sticky through the rest of the expression") {
    const ag4::checked<uint64_t> big(kMax64);
    CHECK_FALSE(((big + 1) - 1).ok());  // would give max again if it were not sticky
    CHECK_FALSE((big * 2 / 2).ok());
    CHECK_FALSE((ag4::checked<uint64_t>(5) - 6 + 100).ok());
}

TEST_CASE("checked: results and mixed operands") {
    CHECK((ag4::checked<uint64_t>(5) + 3).value() == 8);
    CHECK((3 + ag4::checked<uint64_t>(5)).value() == 8);
    CHECK((ag4::checked<uint64_t>(20) - 5u).value() == 15);
    CHECK((ag4::checked<uint64_t>(6) * 7).value() == 42);
    CHECK((ag4::checked<uint64_t>(43) / 7).value() == 6);
    CHECK((ag4::checked<uint64_t>(43) % 7).value() == 1);
    CHECK_FALSE((ag4::checked<uint64_t>(5) + (-1)).ok());  // a negative operand is not representable as unsigned
    CHECK_FALSE((ag4::checked<uint64_t>(5) / 0).ok());
    CHECK_FALSE((ag4::checked<uint64_t>(5) % 0).ok());
}

TEST_CASE("checked: construction from another type checks the range") {
    CHECK(ag4::checked<uint32_t>(uint64_t{0xFFFFFFFF}).ok());
    CHECK_FALSE(ag4::checked<uint32_t>(uint64_t{0x100000000}).ok());
    CHECK_FALSE(ag4::checked<uint32_t>(int64_t{-1}).ok());
    CHECK(ag4::checked<int32_t>(int64_t{-5}).value() == -5);
    CHECK(ag4::checked<uint64_t>().value() == 0);
}

TEST_CASE("checked: compound assignment") {
    ag4::checked<uint64_t> x(10);
    x += 5;
    x *= 2;
    x -= 6;
    CHECK(x.value() == 24);
    x -= 100;
    CHECK_FALSE(x.ok());
    x += 1;
    CHECK_FALSE(x.ok());
}

TEST_CASE("checked: value() throws InvalidStructure with the caller's description") {
    const ag4::checked<uint64_t> bad = ag4::checked<uint64_t>(kMax64) + 1;
    const ag4::Failure f = failure_of([&] { (void)bad.value("tag end"); });
    CHECK(f.status() == AG4_INVALID_STRUCTURE);
    CHECK(std::string(f.what()) == "tag end: arithmetic overflow");
    const ag4::Failure g = failure_of([&] { (void)bad.value(); });
    CHECK(std::string(g.what()) == "size or offset: arithmetic overflow");
}

TEST_CASE("checked: value_or and try_get") {
    const ag4::checked<uint32_t> bad = ag4::checked<uint32_t>(0xFFFFFFFFu) + 1u;
    CHECK(bad.value_or(7) == 7);
    uint32_t out = 9;
    CHECK_FALSE(bad.try_get(out));
    CHECK(out == 9);
    const ag4::checked<uint32_t> good(41u);
    CHECK(good.try_get(out));
    CHECK(out == 41);
    CHECK(good.value_or(7) == 41);
}

TEST_CASE("narrow: converts or throws ValueTooLarge") {
    CHECK(ag4::narrow<int32_t>(uint64_t{0x7FFFFFFF}) == 0x7FFFFFFF);
    const ag4::Failure f = failure_of([] { (void)ag4::narrow<int32_t>(uint64_t{0x80000000}, "picture size"); });
    CHECK(f.status() == AG4_VALUE_TOO_LARGE);
    CHECK(std::string(f.what()) == "picture size does not fit the target type");
    CHECK_THROWS_AS(ag4::narrow<uint32_t>(int64_t{-1}), ag4::Failure);
}

TEST_CASE("range_within: edges, empty ranges and overflow of offset + length") {
    CHECK(ag4::range_within(10, 5, 15));
    CHECK_FALSE(ag4::range_within(10, 6, 15));
    CHECK(ag4::range_within(15, 0, 15));        // an empty range at the end
    CHECK_FALSE(ag4::range_within(16, 0, 15));  // starting behind the end
    CHECK(ag4::range_within(0, 0, 0));
    CHECK_FALSE(ag4::range_within(0, 1, 0));
    CHECK_FALSE(ag4::range_within(kMax64, 2, kMax64));  // offset + length would wrap to 1
    CHECK_FALSE(ag4::range_within(2, kMax64, kMax64));
    CHECK(ag4::range_within(0, kMax64, kMax64));
}

TEST_CASE("range_end: checked sum") {
    CHECK(ag4::range_end(10, 5).value() == 15);
    CHECK_FALSE(ag4::range_end(kMax64, 1).ok());
    CHECK(ag4::range_end(kMax64, 0).value() == kMax64);
}

TEST_CASE("align_up: any alignment, overflow and zero") {
    CHECK(ag4::align_up<uint64_t>(0, 4096).value() == 0);
    CHECK(ag4::align_up<uint64_t>(1, 4096).value() == 4096);
    CHECK(ag4::align_up<uint64_t>(4096, 4096).value() == 4096);
    CHECK(ag4::align_up<uint64_t>(4097, 4096).value() == 8192);
    CHECK(ag4::align_up<uint64_t>(10, 3).value() == 12);  // not a power of two
    CHECK_FALSE(ag4::align_up<uint64_t>(kMax64, 4096).ok());
    CHECK(ag4::align_up<uint64_t>(kMax64 - 4095, 4096).value() == kMax64 - 4095);
    CHECK_FALSE(ag4::align_up<uint64_t>(5, 0).ok());
}
