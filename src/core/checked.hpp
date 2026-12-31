// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Checked arithmetic for sizes and offsets from files (concept 7.1, lesson L3).  Nothing here wraps and nothing relies on the
// undefined behavior of signed overflow.

#include "abi/guard.hpp"

#include <concepts>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace ag4 {

template <class T>
concept CheckedInt = std::integral<T> && !std::same_as<std::remove_cv_t<T>, bool>;

// The primitives return false and leave `out` unchanged if the result does not fit T.

template <CheckedInt T>
[[nodiscard]] constexpr bool checked_add(T a, T b, T& out) noexcept {
    constexpr T max = std::numeric_limits<T>::max();
    if constexpr (std::is_unsigned_v<T>) {
        const T r = static_cast<T>(a + b);
        if (r < a) return false;
        out = r;
    } else {
        constexpr T min = std::numeric_limits<T>::min();
        if ((b > 0 && a > max - b) || (b < 0 && a < min - b)) return false;
        out = static_cast<T>(a + b);
    }
    return true;
}

template <CheckedInt T>
[[nodiscard]] constexpr bool checked_sub(T a, T b, T& out) noexcept {
    if constexpr (std::is_unsigned_v<T>) {
        if (a < b) return false;
    } else {
        constexpr T max = std::numeric_limits<T>::max();
        constexpr T min = std::numeric_limits<T>::min();
        if ((b > 0 && a < min + b) || (b < 0 && a > max + b)) return false;
    }
    out = static_cast<T>(a - b);
    return true;
}

template <CheckedInt T>
[[nodiscard]] constexpr bool checked_mul(T a, T b, T& out) noexcept {
    constexpr T max = std::numeric_limits<T>::max();
    if constexpr (std::is_unsigned_v<T>) {
        if (a != 0 && b > max / a) return false;
    } else {
        constexpr T min = std::numeric_limits<T>::min();
        if (a > 0) {
            if (b > 0) {
                if (a > max / b) return false;
            } else if (b < min / a) {
                return false;
            }
        } else {
            if (b > 0) {
                if (a < min / b) return false;
            } else if (a != 0 && b < max / a) {
                return false;
            }
        }
    }
    // Types narrower than int are promoted to int; the product is known to fit by now.
    using W = std::conditional_t<(sizeof(T) < sizeof(int)), int, T>;
    out = static_cast<T>(static_cast<W>(a) * static_cast<W>(b));
    return true;
}

// Division by zero and, for signed types, min / -1 are refused.
template <CheckedInt T>
[[nodiscard]] constexpr bool checked_div(T a, T b, T& out) noexcept {
    if (b == 0) return false;
    if constexpr (std::is_signed_v<T>) {
        if (a == std::numeric_limits<T>::min() && b == static_cast<T>(-1)) return false;
    }
    out = static_cast<T>(a / b);
    return true;
}

// Remainder with the same refusals as checked_div (min % -1 is undefined in C++).
template <CheckedInt T>
[[nodiscard]] constexpr bool checked_mod(T a, T b, T& out) noexcept {
    if (b == 0) return false;
    if constexpr (std::is_signed_v<T>) {
        if (a == std::numeric_limits<T>::min() && b == static_cast<T>(-1)) return false;
    }
    out = static_cast<T>(a % b);
    return true;
}

// false if v is not representable in To (a negative value is not representable as unsigned).
template <CheckedInt To, CheckedInt From>
[[nodiscard]] constexpr bool checked_narrow(From v, To& out) noexcept {
    if (!std::in_range<To>(v)) return false;
    out = static_cast<To>(v);
    return true;
}

// A value with a sticky overflow flag: write the whole expression, check once.
//
//     const auto end = ag4::checked<uint64_t>(offset) + header + payload * count;
//     if (!end.ok() || end.value() > file_size) ...        // or: end.value("box end") to throw InvalidStructure
template <CheckedInt T>
class checked {
public:
    constexpr checked() noexcept = default;
    constexpr checked(T v) noexcept : v_(v) {}  // implicit on purpose, so plain values mix with checked ones

    // From another integer type: not ok if the value does not fit.
    template <CheckedInt U>
        requires(!std::same_as<U, T>)
    constexpr explicit checked(U v) noexcept : ok_(std::in_range<T>(v)), v_(ok_ ? static_cast<T>(v) : T{}) {}

    static constexpr checked invalid() noexcept {
        checked r;
        r.ok_ = false;
        return r;
    }

    constexpr bool ok() const noexcept { return ok_; }

    // The value, or Failure(InvalidStructure) if any step overflowed.
    T value(std::string_view what = "size or offset") const {
        if (!ok_) throw Failure(AG4_INVALID_STRUCTURE, std::string(what) + ": arithmetic overflow");
        return v_;
    }
    constexpr T value_or(T fallback) const noexcept { return ok_ ? v_ : fallback; }
    constexpr bool try_get(T& out) const noexcept {
        if (!ok_) return false;
        out = v_;
        return true;
    }

    friend constexpr checked operator+(checked a, checked b) noexcept { return combine(a, b, &checked_add<T>); }
    friend constexpr checked operator-(checked a, checked b) noexcept { return combine(a, b, &checked_sub<T>); }
    friend constexpr checked operator*(checked a, checked b) noexcept { return combine(a, b, &checked_mul<T>); }
    friend constexpr checked operator/(checked a, checked b) noexcept { return combine(a, b, &checked_div<T>); }
    friend constexpr checked operator%(checked a, checked b) noexcept { return combine(a, b, &checked_mod<T>); }

    // Plain integers of any type on either side.
    template <CheckedInt U> friend constexpr checked operator+(checked a, U b) noexcept { return a + checked(b); }
    template <CheckedInt U> friend constexpr checked operator+(U a, checked b) noexcept { return checked(a) + b; }
    template <CheckedInt U> friend constexpr checked operator-(checked a, U b) noexcept { return a - checked(b); }
    template <CheckedInt U> friend constexpr checked operator-(U a, checked b) noexcept { return checked(a) - b; }
    template <CheckedInt U> friend constexpr checked operator*(checked a, U b) noexcept { return a * checked(b); }
    template <CheckedInt U> friend constexpr checked operator*(U a, checked b) noexcept { return checked(a) * b; }
    template <CheckedInt U> friend constexpr checked operator/(checked a, U b) noexcept { return a / checked(b); }
    template <CheckedInt U> friend constexpr checked operator/(U a, checked b) noexcept { return checked(a) / b; }
    template <CheckedInt U> friend constexpr checked operator%(checked a, U b) noexcept { return a % checked(b); }
    template <CheckedInt U> friend constexpr checked operator%(U a, checked b) noexcept { return checked(a) % b; }

    template <class U>
        requires(CheckedInt<U> || std::same_as<U, checked>)
    constexpr checked& operator+=(U b) noexcept { return *this = *this + b; }
    template <class U>
        requires(CheckedInt<U> || std::same_as<U, checked>)
    constexpr checked& operator-=(U b) noexcept { return *this = *this - b; }
    template <class U>
        requires(CheckedInt<U> || std::same_as<U, checked>)
    constexpr checked& operator*=(U b) noexcept { return *this = *this * b; }
    template <class U>
        requires(CheckedInt<U> || std::same_as<U, checked>)
    constexpr checked& operator/=(U b) noexcept { return *this = *this / b; }
    template <class U>
        requires(CheckedInt<U> || std::same_as<U, checked>)
    constexpr checked& operator%=(U b) noexcept { return *this = *this % b; }

private:
    static constexpr checked combine(checked a, checked b, bool (*op)(T, T, T&) noexcept) noexcept {
        checked r;
        r.ok_ = a.ok_ && b.ok_ && op(a.v_, b.v_, r.v_);
        if (!r.ok_) r.v_ = T{};
        return r;
    }

    bool ok_ = true;
    T v_{};
};

// Converts or throws Failure(ValueTooLarge).
template <CheckedInt To, CheckedInt From>
To narrow(From v, std::string_view what = "value") {
    if (!std::in_range<To>(v)) throw Failure(AG4_VALUE_TOO_LARGE, std::string(what) + " does not fit the target type");
    return static_cast<To>(v);
}

// True iff [offset, offset + length) lies inside [0, total), without ever computing offset + length.
constexpr bool range_within(uint64_t offset, uint64_t length, uint64_t total) noexcept {
    return offset <= total && length <= total - offset;
}

constexpr checked<uint64_t> range_end(uint64_t offset, uint64_t length) noexcept {
    return checked<uint64_t>(offset) + length;
}

// Rounds up to a multiple of `alignment` (any value except 0); not ok on overflow or alignment == 0.
template <std::unsigned_integral T>
constexpr checked<T> align_up(T value, T alignment) noexcept {
    if (alignment == 0) return checked<T>::invalid();
    const T rem = static_cast<T>(value % alignment);
    if (rem == 0) return checked<T>(value);
    return checked<T>(value) + static_cast<T>(alignment - rem);
}

}  // namespace ag4
