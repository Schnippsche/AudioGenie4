// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

#include "abi/guard.hpp"
#include "config/field_map.hpp"
#include "config/options.hpp"
#include "config/tag_rules.hpp"
#include "core/limits.hpp"

#include <ag4/ag4.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace ag4 {

struct LogSink {
    ag4_log_fn fn = nullptr;
    void* user = nullptr;
    friend bool operator==(const LogSink&, const LogSink&) = default;
};

// The lines of the map and of the lists per field: immutable and shared, so that opening a file copies a pointer.
class SharedFieldSetup {
public:
    const FieldSetup& operator*() const noexcept {
        static const FieldSetup none;
        return setup_ ? *setup_ : none;
    }
    void replace(FieldSetup setup) { setup_ = setup.empty() ? nullptr : std::make_shared<const FieldSetup>(std::move(setup)); }
    friend bool operator==(const SharedFieldSetup& a, const SharedFieldSetup& b) { return a.setup_ == b.setup_ || *a == *b; }

private:
    std::shared_ptr<const FieldSetup> setup_;
};

// All option values.  A plain, copyable value: a handle copies one when it is opened.  Not thread-safe by itself (ag4_config adds a mutex).
class ConfigValues {
public:
    ConfigValues();

    int64_t get_int(int32_t option) const;
    std::string get_string(int32_t option) const;
    const TagRules& tag_rules() const noexcept { return tag_rules_; }
    const FieldSetup& field_setup() const noexcept { return *field_setup_; }
    template <class E>
    E get_enum(int32_t option) const {
        return static_cast<E>(get_int(option));
    }

    // Type and range checked; no check of combinations.  Call validate() afterwards (a text load does it once for all lines).
    void assign_int(int32_t option, int64_t value);
    // assign_int + validate(); the value is unchanged if either refuses.
    void set_int(int32_t option, int64_t value);
    // assign_string checks the value alone, set_string the combinations too.
    void assign_string(int32_t option, std::string_view value);
    void set_string(int32_t option, std::string_view value);
    // One line of the map or of a list per field; the value alone is checked.
    void assign_field(std::string_view key, std::string_view value);
    // The lists, the map and SecondaryTags of `other` (ag4_set_tag_rules).
    void take_tag_rules(const ConfigValues& other);

    // The rules for combinations of options (Failure(InvalidArgument) if violated).
    void validate() const;

    Limits limits() const;

    LogSink log;

    friend bool operator==(const ConfigValues&, const ConfigValues&) = default;

private:
    std::array<int64_t, kOptionCount> ints_{};
    std::string link_base_directory_;
    TagRules tag_rules_{};
    SharedFieldSetup field_setup_{};
};

}  // namespace ag4
