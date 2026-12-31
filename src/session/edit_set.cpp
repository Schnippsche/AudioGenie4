// SPDX-License-Identifier: LGPL-2.1-or-later
#include "session/edit_set.hpp"

#include <algorithm>
#include <utility>

namespace ag4 {

FieldEdit& EditSet::slot(Field f) {
    ++calls_;
    auto at = std::find_if(edits_.begin(), edits_.end(), [&](const FieldEdit& e) { return e.field == f; });
    if (at == edits_.end()) at = edits_.insert(edits_.end(), FieldEdit{f, std::nullopt});
    at->order = calls_;
    return *at;
}

void EditSet::set(Field f, std::string utf8) { slot(f).value = std::move(utf8); }

void EditSet::remove(Field f) { slot(f).value.reset(); }

const FieldEdit* EditSet::find(Field f) const noexcept {
    for (const FieldEdit& e : edits_)
        if (e.field == f) return &e;
    return nullptr;
}

}  // namespace ag4
