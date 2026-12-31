// SPDX-License-Identifier: LGPL-2.1-or-later
// The general fields (concept 9): ag4_get_field, ag4_get_field_count, ag4_get_field_value.  The values are those of field_values (M2.3),
// in the priority of the tag types.
#include "abi/guard.hpp"
#include "abi/strings.hpp"
#include "session/file.hpp"
#include "session/ids.hpp"
#include "tags/fields.hpp"
#include "write/field_union.hpp"

#include <ag4/ag4.h>

#include <optional>
#include <string>
#include <vector>

namespace {

ag4::Field field_of(int32_t field) {
    if (field <= AG4_FIELD_NONE || field > AG4_FIELD_REPLAYGAIN_ALBUM)
        throw ag4::Failure(AG4_INVALID_ARGUMENT, "the field " + std::to_string(field) + " is not one of AG4_FIELD_*");
    return static_cast<ag4::Field>(field);
}

}  // namespace

namespace ag4 {
namespace {
// How the handle reads a general field: the map, and the list of the field or of the group (nullptr: the container's own order).
struct Reading {
    FieldView view{};
    const RuleList* list = nullptr;
};
Reading reading_of(const ag4_file& file, Field field, const FieldNames* names = nullptr) {
    Reading r;
    r.view.names = names;
    r.view.setup = &file.config.field_setup();
    if (const std::optional<RuleGroup> g = rule_group(file.model.format.container)) r.list = &r.view.list(*g, RuleListKind::Read, field, file.config.tag_rules()[*g].read);
    return r;
}
std::vector<std::string> values_of(const ag4_file& file, Field field, const FieldNames* names = nullptr) {
    const Reading r = reading_of(file, field, names);
    return field_values(file.model, field, r.list, r.view);
}
std::vector<std::string> values_in(const ag4_file& file, int64_t tag_id, Field field) {
    return field_values(file.model.tags[lookup_id(file, tag_id, IdEntry::What::Tag, "tag").tag_index], field, reading_of(file, field).view);
}
// A value that is not there is an ordinary answer (most files lack some field an application asks for), so the getters report it without an exception: one costs
// several microseconds, a tenth of the time of a scan.
ag4_status no_value_at(ag4_error** err, size_t count, int32_t index) {
    if (!err) return AG4_NOT_FOUND;
    return report(err, AG4_NOT_FOUND, ("the field has " + std::to_string(count) + " values, not one at index " + std::to_string(index)).c_str());
}
Field field_named(FieldNames& names, const char* name) {
    if (!name) throw Failure(AG4_INVALID_ARGUMENT, "name must not be null");
    check_field_name(name);
    return names.of(name);
}

// Whether the map gives the year or the date an entry of its own in a tag of this file.
bool year_and_date_apart(const ag4_file& file) {
    const std::optional<RuleGroup> g = rule_group(file.model.format.container);
    const FieldView view{&file.config.field_setup(), nullptr};
    for (size_t k = 0; g && k < kMapKinds; ++k)
        if (const auto kind = static_cast<MapKind>(k); group_has_kind(*g, kind) && (view.entries(kind, Field::Year) || view.entries(kind, Field::Date))) return true;
    return false;
}

// What the calls for general and named fields that wait for the save leave of a field: its value, nothing for a removed one, and `untouched` where no call names it.  The text is the
// caller's; of the fields that are parts of one value each answers what it is by then: the total of a track "3/12", the year of a date.
struct Edited {
    bool untouched = true;
    std::optional<std::string> value;
};
Edited edited_value(const ag4_file& file, Field field) {
    const EditSet edits = union_of(file.tag_edits).edits;
    const auto given = [&](Field f) -> std::optional<Edited> {
        const FieldEdit* e = edits.find(f);
        return e ? std::optional(Edited{false, e->value}) : std::nullopt;
    };
    const auto not_empty = [](std::string text) { return Edited{false, text.empty() ? std::nullopt : std::optional(std::move(text))}; };
    switch (field) {
        case Field::Year:
        case Field::Date: {   // one value: Date decides, in MP4 and ASF files the later call; a Year after a removal of Date is the value of both
            const FieldEdit* date = edits.find(Field::Date);
            if (year_decides(file.tag_edits, file.model.format.container)) {
                if (year_and_date_apart(file)) return given(field).value_or(Edited{});
                date = nullptr;
            }
            if (!date) return given(Field::Year).value_or(Edited{});
            return field == Field::Year && date->value ? not_empty(year_of_date(*date->value)) : Edited{false, date->value};
        }
        case Field::Track:
        case Field::Disc: {
            Edited number = given(field).value_or(Edited{});
            const std::string text = number.value.value_or(std::string());
            const size_t slash = text.find('/');
            if (slash != std::string::npos && given(field == Field::Track ? Field::TrackTotal : Field::DiscTotal)) return not_empty(text.substr(0, slash));   // the total has a call of its own
            return number;
        }
        case Field::TrackTotal:
        case Field::DiscTotal: {
            if (const auto total = given(field)) return *total;
            const std::string text = given(field == Field::TrackTotal ? Field::Track : Field::Disc).value_or(Edited{}).value.value_or(std::string());
            const size_t slash = text.find('/');
            if (slash != std::string::npos && slash + 1 < text.size()) return not_empty(text.substr(slash + 1));
            return {};
        }
        default: return given(field).value_or(Edited{});
    }
}

ag4_status copy_edited(const ag4_file& h, Field field, const FieldNames* names, char* buf, int32_t buf_size, int32_t* needed, ag4_error** err) {
    Edited e = edited_value(h, field);
    if (e.untouched) {
        std::vector<std::string> values = values_of(h, field, names);
        if (!values.empty()) e.value = std::move(values.front());
    }
    if (!e.value) return report(err, AG4_NOT_FOUND, e.untouched ? "the file has no value for this field" : "the field was removed");
    return copy_out(*e.value, buf, buf_size, needed);
}
}  // namespace
}  // namespace ag4

extern "C" {

ag4_status AG4_CALL ag4_get_field(const ag4_file* file, int32_t field, char* buf, int32_t buf_size, int32_t* needed, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        const ag4::Field f = field_of(field);
        return ag4::with_shared(*file, [&](const ag4_file& h) -> ag4_status {
            const std::vector<std::string> values = ag4::values_of(h, f);
            if (values.empty()) return ag4::report(err, AG4_NOT_FOUND, "the file has no value for this field");
            return ag4::copy_out(values.front(), buf, buf_size, needed);
        });
    });
}

ag4_status AG4_CALL ag4_get_field_count(const ag4_file* file, int32_t field, int32_t* count, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !count) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file and count must not be null");
        const ag4::Field f = field_of(field);
        ag4::with_shared(*file, [&](const ag4_file& h) { *count = static_cast<int32_t>(ag4::values_of(h, f).size()); });
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_get_field_value(const ag4_file* file, int32_t field, int32_t index, char* buf, int32_t buf_size, int32_t* needed,
                                        ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        const ag4::Field f = field_of(field);
        return ag4::with_shared(*file, [&](const ag4_file& h) -> ag4_status {
            const std::vector<std::string> values = ag4::values_of(h, f);
            if (index < 0 || static_cast<size_t>(index) >= values.size())
                return ag4::no_value_at(err, values.size(), index);
            return ag4::copy_out(values[static_cast<size_t>(index)], buf, buf_size, needed);
        });
    });
}

ag4_status AG4_CALL ag4_get_field_tag(const ag4_file* file, int32_t field, int64_t* tag_id, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !tag_id) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file and tag_id must not be null");
        const ag4::Field f = field_of(field);
        return ag4::with_shared(*file, [&](const ag4_file& h) -> ag4_status {
            const ag4::Reading r = ag4::reading_of(h, f);
            const ag4::TagInstance* t = ag4::field_source(h.model, f, {}, r.list, r.view);
            if (!t) return ag4::report(err, AG4_NOT_FOUND, "the file has no value for this field");
            *tag_id = static_cast<int64_t>(h.id_base + t->id);
            return AG4_OK;
        });
    });
}

ag4_status AG4_CALL ag4_get_tag_field(const ag4_file* file, int64_t tag_id, int32_t field, char* buf, int32_t buf_size, int32_t* needed, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        const ag4::Field f = field_of(field);
        return ag4::with_shared(*file, [&](const ag4_file& h) -> ag4_status {
            const std::vector<std::string> values = ag4::values_in(h, tag_id, f);
            if (values.empty()) return ag4::report(err, AG4_NOT_FOUND, "the tag has no value for this field");
            return ag4::copy_out(values.front(), buf, buf_size, needed);
        });
    });
}

ag4_status AG4_CALL ag4_get_tag_field_count(const ag4_file* file, int64_t tag_id, int32_t field, int32_t* count, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !count) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file and count must not be null");
        const ag4::Field f = field_of(field);
        ag4::with_shared(*file, [&](const ag4_file& h) {
            *count = static_cast<int32_t>(ag4::values_in(h, tag_id, f).size());
        });
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_get_tag_field_value(const ag4_file* file, int64_t tag_id, int32_t field, int32_t index, char* buf, int32_t buf_size, int32_t* needed,
                                            ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        const ag4::Field f = field_of(field);
        return ag4::with_shared(*file, [&](const ag4_file& h) -> ag4_status {
            const std::vector<std::string> values = ag4::values_in(h, tag_id, f);
            if (index < 0 || static_cast<size_t>(index) >= values.size())
                return ag4::no_value_at(err, values.size(), index);
            return ag4::copy_out(values[static_cast<size_t>(index)], buf, buf_size, needed);
        });
    });
}

ag4_status AG4_CALL ag4_get_named_field(const ag4_file* file, const char* name_utf8, char* buf, int32_t buf_size, int32_t* needed, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        ag4::FieldNames names;
        const ag4::Field f = ag4::field_named(names, name_utf8);
        return ag4::with_shared(*file, [&](const ag4_file& h) -> ag4_status {
            const std::vector<std::string> values = ag4::values_of(h, f, &names);
            if (values.empty()) return ag4::report(err, AG4_NOT_FOUND, "the file has no value for this field");
            return ag4::copy_out(values.front(), buf, buf_size, needed);
        });
    });
}

ag4_status AG4_CALL ag4_get_named_field_count(const ag4_file* file, const char* name_utf8, int32_t* count, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !count) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file and count must not be null");
        ag4::FieldNames names;
        const ag4::Field f = ag4::field_named(names, name_utf8);
        ag4::with_shared(*file, [&](const ag4_file& h) { *count = static_cast<int32_t>(ag4::values_of(h, f, &names).size()); });
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_get_named_field_value(const ag4_file* file, const char* name_utf8, int32_t index, char* buf, int32_t buf_size, int32_t* needed, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        ag4::FieldNames names;
        const ag4::Field f = ag4::field_named(names, name_utf8);
        return ag4::with_shared(*file, [&](const ag4_file& h) -> ag4_status {
            const std::vector<std::string> values = ag4::values_of(h, f, &names);
            if (index < 0 || static_cast<size_t>(index) >= values.size())
                return ag4::no_value_at(err, values.size(), index);
            return ag4::copy_out(values[static_cast<size_t>(index)], buf, buf_size, needed);
        });
    });
}

ag4_status AG4_CALL ag4_get_edited_field(const ag4_file* file, int32_t field, char* buf, int32_t buf_size, int32_t* needed, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        const ag4::Field f = field_of(field);
        return ag4::with_shared(*file, [&](const ag4_file& h) { return ag4::copy_edited(h, f, nullptr, buf, buf_size, needed, err); });
    });
}

ag4_status AG4_CALL ag4_get_edited_named_field(const ag4_file* file, const char* name_utf8, char* buf, int32_t buf_size, int32_t* needed, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        return ag4::with_shared(*file, [&](const ag4_file& h) {
            ag4::FieldNames names = h.tag_edits.names();   // the numbers the set has given its names
            const ag4::Field f = ag4::field_named(names, name_utf8);
            return ag4::copy_edited(h, f, &names, buf, buf_size, needed, err);
        });
    });
}

}  // extern "C"
