// SPDX-License-Identifier: LGPL-2.1-or-later
#include "config/values.hpp"

#include "core/checked.hpp"

namespace ag4 {
namespace {

const OptionInfo& require_option(int32_t option, bool want_string) {
    const OptionInfo* info = find_option(option);
    if (!info) throw Failure(AG4_INVALID_ARGUMENT, "unknown option " + std::to_string(option));
    const bool is_string = info->type == OptionType::String;
    if (is_string != want_string)
        throw Failure(AG4_INVALID_ARGUMENT, std::string(info->key) + (is_string ? " is a string option" : " is not a string option"));
    return *info;
}

size_t idx(int32_t option) {
    return option_index(*find_option(option));
}

}  // namespace

ConfigValues::ConfigValues() {
    for (const OptionInfo& o : all_options())
        if (o.type != OptionType::String) ints_[option_index(o)] = o.def;
}

int64_t ConfigValues::get_int(int32_t option) const {
    return ints_[option_index(require_option(option, false))];
}

std::string ConfigValues::get_string(int32_t option) const {
    (void)require_option(option, true);
    if (const auto rule = rule_option(option)) return print_rule_list(tag_rules_[rule->group].list(rule->kind), rule->kind);
    return link_base_directory_;
}

void ConfigValues::assign_int(int32_t option, int64_t value) {
    const OptionInfo& info = require_option(option, false);
    const std::string problem = check_value(info, value);
    if (!problem.empty()) throw Failure(AG4_INVALID_ARGUMENT, problem);
    ints_[option_index(info)] = value;
}

void ConfigValues::set_int(int32_t option, int64_t value) {
    const OptionInfo& info = require_option(option, false);
    const size_t i = option_index(info);
    const int64_t saved = ints_[i];
    assign_int(option, value);
    try {
        validate();
    } catch (...) {
        ints_[i] = saved;
        throw;
    }
}

void ConfigValues::assign_string(int32_t option, std::string_view value) {
    const OptionInfo& info = require_option(option, true);
    const std::string key = info.key;
    if (static_cast<int64_t>(value.size()) > kMaxStringOption)
        throw Failure(AG4_INVALID_ARGUMENT, key + " is longer than " + std::to_string(kMaxStringOption) + " bytes");
    if (value.find_first_of(std::string_view("\0\r\n", 3)) != std::string_view::npos)
        throw Failure(AG4_INVALID_ARGUMENT, key + " must not contain a line break or a NUL");
    if (!value.empty() && (value.front() == ' ' || value.front() == '\t' || value.back() == ' ' || value.back() == '\t'))
        throw Failure(AG4_INVALID_ARGUMENT, key + " must not start or end with blanks");
    if (const auto rule = rule_option(option)) tag_rules_[rule->group].list(rule->kind) = parse_rule_list(rule->group, rule->kind, key, value);
    else link_base_directory_ = std::string(value);
}

void ConfigValues::set_string(int32_t option, std::string_view value) {
    const TagRules saved = tag_rules_;
    assign_string(option, value);
    try {
        validate();
    } catch (...) {
        tag_rules_ = saved;   // the only strings that take part in a combination
        throw;
    }
}

void ConfigValues::assign_field(std::string_view key, std::string_view value) {
    FieldSetup setup = field_setup();
    assign_field_line(setup, key, value);
    field_setup_.replace(std::move(setup));
}

void ConfigValues::take_tag_rules(const ConfigValues& other) {
    tag_rules_ = other.tag_rules_;
    field_setup_ = other.field_setup_;
    ints_[idx(AG4_OPT_SECONDARY_TAGS)] = other.ints_[idx(AG4_OPT_SECONDARY_TAGS)];
}

void ConfigValues::validate() const {
    check_rule_combinations(tag_rules_);
    check_field_lists(field_setup(), tag_rules_);
    const int64_t version = ints_[idx(AG4_OPT_ID3V2_VERSION)];
    const int64_t encoding = ints_[idx(AG4_OPT_ID3V2_ENCODING)];
    if (version == 3 && (encoding == AG4_ID3V2_UTF16BE || encoding == AG4_ID3V2_UTF8)) {
        throw Failure(AG4_INVALID_ARGUMENT,
                      std::string("Id3v2Encoding ") + enum_name(*find_option(AG4_OPT_ID3V2_ENCODING), encoding) + " needs Id3v2Version 4");
    }
    const int64_t max_padding = ints_[idx(AG4_OPT_MAX_PADDING)];
    for (const int32_t id : {AG4_OPT_PADDING_ID3V2, AG4_OPT_PADDING_MP4, AG4_OPT_PADDING_FLAC, AG4_OPT_PADDING_ASF, AG4_OPT_PADDING_OPUS_TAGS, AG4_OPT_PADDING_RIFF}) {
        const int64_t padding = ints_[idx(id)];
        if (padding > max_padding) {
            throw Failure(AG4_INVALID_ARGUMENT, std::string(find_option(id)->key) + " of " + std::to_string(padding) +
                                                    " exceeds MaxPadding of " + std::to_string(max_padding));
        }
    }
}

Limits ConfigValues::limits() const {
    Limits l;
    l.max_tag_size = static_cast<uint64_t>(get_int(AG4_OPT_MAX_TAG_SIZE));
    l.max_picture_size = static_cast<uint64_t>(get_int(AG4_OPT_MAX_PICTURE_SIZE));
    l.max_pictures_per_file = narrow<uint32_t>(get_int(AG4_OPT_MAX_PICTURES_PER_FILE), "MaxPicturesPerFile");
    l.max_tags_per_file = narrow<uint32_t>(get_int(AG4_OPT_MAX_TAGS_PER_FILE), "MaxTagsPerFile");
    l.max_items_per_tag = narrow<uint32_t>(get_int(AG4_OPT_MAX_ITEMS_PER_TAG), "MaxItemsPerTag");
    l.max_decompressed_per_tag = static_cast<uint64_t>(get_int(AG4_OPT_MAX_DECOMPRESSED_PER_TAG));
    l.max_nesting_depth = narrow<uint32_t>(get_int(AG4_OPT_MAX_NESTING_DEPTH), "MaxNestingDepth");
    l.max_chapter_nodes = narrow<uint32_t>(get_int(AG4_OPT_MAX_CHAPTER_NODES), "MaxChapterNodes");
    l.max_memory_per_handle = static_cast<uint64_t>(get_int(AG4_OPT_MAX_MEMORY_PER_HANDLE));
    l.max_scan_without_structure = static_cast<uint64_t>(get_int(AG4_OPT_MAX_SCAN_WITHOUT_STRUCTURE));
    l.max_scan_bytes_per_analysis = static_cast<uint64_t>(get_int(AG4_OPT_MAX_SCAN_BYTES_PER_ANALYSIS));
    l.max_mp4_sample_ranges = static_cast<uint64_t>(get_int(AG4_OPT_MAX_MP4_SAMPLE_RANGES));
    l.max_ogg_pages = static_cast<uint64_t>(get_int(AG4_OPT_MAX_OGG_PAGES));
    return l;
}

}  // namespace ag4
