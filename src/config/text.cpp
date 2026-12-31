// SPDX-License-Identifier: LGPL-2.1-or-later
#include "config/text.hpp"

#include <cctype>
#include <charconv>
#include <string>
#include <system_error>

namespace ag4 {
namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

bool iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    return true;
}

[[noreturn]] void bad(const OptionInfo& info, const std::string& problem, std::string_view got) {
    throw Failure(AG4_INVALID_ARGUMENT, std::string(info.key) + " " + problem + ", got '" + std::string(got) + "'");
}

// Applies one value; the caller adds the line number to any Failure.
void apply(ConfigValues& values, const OptionInfo& info, std::string_view text) {
    switch (info.type) {
        case OptionType::Int: {
            int64_t v = 0;
            const char* end = text.data() + text.size();
            const auto [ptr, ec] = std::from_chars(text.data(), end, v);
            if (text.empty() || ec != std::errc() || ptr != end) bad(info, "needs a decimal integer", text);
            values.assign_int(info.id, v);
            return;
        }
        case OptionType::Bool: {
            if (iequals(text, "true") || text == "1")
                values.assign_int(info.id, 1);
            else if (iequals(text, "false") || text == "0")
                values.assign_int(info.id, 0);
            else
                bad(info, "needs true or false", text);
            return;
        }
        case OptionType::Enum: {
            for (const EnumName& n : info.names) {
                if (text == n.name) {
                    values.assign_int(info.id, n.value);
                    return;
                }
            }
            std::string list;
            for (const EnumName& n : info.names) list += (list.empty() ? "" : ", ") + std::string(n.name);
            bad(info, "needs one of " + list, text);
        }
        case OptionType::String:
            values.assign_string(info.id, text);
            return;
    }
}

}  // namespace

std::vector<std::string> load_text(ConfigValues& values, std::string_view text) {
    ConfigValues scratch = values;
    std::vector<std::string> warnings;
    size_t line_no = 0;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string_view::npos) eol = text.size();
        const std::string_view line = trim(text.substr(pos, eol - pos));
        pos = eol + 1;
        ++line_no;
        if (line.empty() || line.front() == '#' || line.front() == ';') continue;

        const std::string where = "line " + std::to_string(line_no) + ": ";
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) throw Failure(AG4_INVALID_ARGUMENT, where + "expected 'key = value'");
        const std::string_view key = trim(line.substr(0, eq));
        const std::string_view value = trim(line.substr(eq + 1));

        const OptionInfo* info = find_option(key);
        if (!info && !is_field_setup_key(key)) {
            warnings.push_back(where + "unknown key '" + std::string(key) + "'");
            continue;
        }
        try {
            if (info) apply(scratch, *info, value);
            else scratch.assign_field(key, value);
        } catch (const Failure& f) {
            throw Failure(f.status(), where + f.what());
        }
    }
    scratch.validate();
    values = std::move(scratch);
    return warnings;
}

std::string save_text(const ConfigValues& values) {
    std::string out = "# AudioGenie4 configuration\n";
    for (const OptionInfo& o : all_options()) {
        std::string value;
        switch (o.type) {
            case OptionType::Int: value = std::to_string(values.get_int(o.id)); break;
            case OptionType::Bool: value = values.get_int(o.id) ? "true" : "false"; break;
            case OptionType::Enum: value = enum_name(o, values.get_int(o.id)); break;
            case OptionType::String: value = values.get_string(o.id); break;
        }
        out += o.key;
        out += value.empty() ? std::string(" =") : " = " + value;
        out += '\n';
    }
    out += print_field_setup(values.field_setup());
    return out;
}

}  // namespace ag4
