// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The table of all configuration options (concept 5.3): id, text key, type, default and range.  It is the single source of truth.

#include <ag4/ag4.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace ag4 {

enum class OptionType : uint8_t { Int, Bool, Enum, String };

struct EnumName {
    int64_t value;
    const char* name;
};

struct OptionInfo {
    int32_t id;
    const char* key;  // the key of the text format, case-sensitive
    OptionType type;
    int64_t def;      // Int, Bool, Enum (a String option's default is the empty string)
    int64_t min;      // Int: lowest value; Bool: 0; Enum: lowest listed value; String: 0
    int64_t max;      // Int: highest value; Bool: 1; Enum: highest listed value; String: kMaxStringOption (bytes)
    std::span<const EnumName> names;  // Enum only
};

inline constexpr size_t kOptionCount = 78;
inline constexpr int64_t kMaxStringOption = 32767;  // bytes

std::span<const OptionInfo> all_options() noexcept;
const OptionInfo* find_option(int32_t id) noexcept;
const OptionInfo* find_option(std::string_view key) noexcept;
size_t option_index(const OptionInfo& info) noexcept;  // position in all_options(); info must come from this table

// Empty if v is acceptable for the option, otherwise what is wrong, e.g. "MaxTagSize must be in 1024..4294967295".
std::string check_value(const OptionInfo& info, int64_t v);
const char* enum_name(const OptionInfo& info, int64_t v) noexcept;  // nullptr if v is not a listed value

}  // namespace ag4
