// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "core/checked.hpp"

#include <cstdint>
#include <iterator>
#include <string>
#include <type_traits>

namespace {

enum class Op { Add, Sub, Mul, Div, Mod };
enum class Ty { U8, U32, U64, I32, I64 };

struct Row {
    Op op;
    Ty ty;
    uint64_t a;
    uint64_t b;
    bool ok;
    uint64_t result;
};

// Expected results computed by tools/check/gen_checked_cases.py with arbitrary-precision integers.
const Row kRows[] = {
#include "checked_reference.inc"
};

template <class T>
uint64_t bits_of(T v) {
    if constexpr (std::is_signed_v<T>)
        return static_cast<uint64_t>(static_cast<int64_t>(v));
    else
        return static_cast<uint64_t>(v);
}

template <class T>
bool apply(Op op, T a, T b, T& out) {
    switch (op) {
        case Op::Add: return ag4::checked_add(a, b, out);
        case Op::Sub: return ag4::checked_sub(a, b, out);
        case Op::Mul: return ag4::checked_mul(a, b, out);
        case Op::Div: return ag4::checked_div(a, b, out);
        case Op::Mod: return ag4::checked_mod(a, b, out);
    }
    return false;
}

template <class T>
ag4::checked<T> apply_class(Op op, ag4::checked<T> a, ag4::checked<T> b) {
    switch (op) {
        case Op::Add: return a + b;
        case Op::Sub: return a - b;
        case Op::Mul: return a * b;
        case Op::Div: return a / b;
        case Op::Mod: return a % b;
    }
    return ag4::checked<T>::invalid();
}

template <class T>
void run(const Row& row) {
    const T a = static_cast<T>(row.a);
    const T b = static_cast<T>(row.b);
    T out = static_cast<T>(77);  // sentinel: must stay unchanged on failure
    const bool ok = apply<T>(row.op, a, b, out);
    INFO("op " << static_cast<int>(row.op) << " type " << static_cast<int>(row.ty) << " a=" << row.a << " b=" << row.b);
    REQUIRE(ok == row.ok);
    if (ok)
        CHECK(bits_of(out) == row.result);
    else
        CHECK(out == static_cast<T>(77));

    const ag4::checked<T> c = apply_class<T>(row.op, ag4::checked<T>(a), ag4::checked<T>(b));
    REQUIRE(c.ok() == row.ok);
    if (c.ok()) CHECK(bits_of(c.value()) == row.result);
}

}  // namespace

TEST_CASE("checked primitives and checked<T> agree with the Python reference") {
    REQUIRE(std::size(kRows) > 1000);
    for (const Row& row : kRows) {
        switch (row.ty) {
            case Ty::U8: run<uint8_t>(row); break;
            case Ty::U32: run<uint32_t>(row); break;
            case Ty::U64: run<uint64_t>(row); break;
            case Ty::I32: run<int32_t>(row); break;
            case Ty::I64: run<int64_t>(row); break;
        }
    }
}

TEST_CASE("checked_narrow: representable and not representable values") {
    int32_t i32 = 0;
    CHECK(ag4::checked_narrow(uint64_t{0x7FFFFFFF}, i32));
    CHECK(i32 == 0x7FFFFFFF);
    i32 = 5;
    CHECK_FALSE(ag4::checked_narrow(uint64_t{0x80000000}, i32));
    CHECK(i32 == 5);  // unchanged
    CHECK_FALSE(ag4::checked_narrow(int64_t{0x80000000LL}, i32));
    CHECK(i32 == 5);

    uint32_t u32 = 0;
    CHECK_FALSE(ag4::checked_narrow(int64_t{-1}, u32));  // a negative value is not representable as unsigned
    CHECK(ag4::checked_narrow(int64_t{4294967295LL}, u32));
    CHECK(u32 == 0xFFFFFFFFu);
    CHECK_FALSE(ag4::checked_narrow(uint64_t{4294967296ULL}, u32));
}
