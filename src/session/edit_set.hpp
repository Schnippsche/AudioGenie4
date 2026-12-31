// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The pending changes of a handle (M3): per general field either a new UTF-8 value or a removal.  A later edit of a field replaces the
// earlier one in place, so the order is the order of the first edit of each field.  Not synchronised: it is changed and read only inside the
// exclusive scope of the handle.

#include "core/enums.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ag4 {

struct FieldEdit {
    Field field = Field::None;
    std::optional<std::string> value;   // nullopt = remove the field
    uint32_t order = 0;                 // of its last call in the EditSet, from 1
};

class EditSet {
public:
    void set(Field f, std::string utf8);
    void remove(Field f);
    bool empty() const noexcept { return edits_.empty(); }
    void clear() noexcept { edits_.clear(); }
    const std::vector<FieldEdit>& edits() const noexcept { return edits_; }
    const FieldEdit* find(Field f) const noexcept;

private:
    FieldEdit& slot(Field f);
    std::vector<FieldEdit> edits_;
    uint32_t calls_ = 0;
};

}  // namespace ag4
