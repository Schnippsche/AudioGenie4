// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "config/options.hpp"

#include <ag4/ag4.h>

#include <cctype>
#include <set>
#include <string>
#include <utility>
#include <vector>

TEST_CASE("option table: complete, unique and consistent") {
    const auto options = ag4::all_options();
    CHECK(options.size() == ag4::kOptionCount);
    std::set<int32_t> ids;
    std::set<std::string> keys;
    int32_t previous = 0;
    for (const ag4::OptionInfo& o : options) {
        INFO(o.key);
        CHECK(o.id > previous);  // ascending
        previous = o.id;
        ids.insert(o.id);
        keys.insert(o.key);
        for (const char* p = o.key; *p; ++p) CHECK((std::isalnum(static_cast<unsigned char>(*p)) || (*p == '.' && o.id >= 700)));
        if (o.type == ag4::OptionType::Int || o.type == ag4::OptionType::Bool) {
            CHECK(o.min <= o.def);
            CHECK(o.def <= o.max);
        }
        if (o.type == ag4::OptionType::Bool) {
            CHECK(o.min == 0);
            CHECK(o.max == 1);
        }
        if (o.type == ag4::OptionType::Enum) {
            REQUIRE_FALSE(o.names.empty());
            CHECK(ag4::enum_name(o, o.def) != nullptr);
        } else {
            CHECK(o.names.empty());
        }
    }
    CHECK(ids.size() == options.size());
    CHECK(keys.size() == options.size());
}

TEST_CASE("option table: lookup by id and by key") {
    const ag4::OptionInfo* a = ag4::find_option(AG4_OPT_MAX_TAG_SIZE);
    REQUIRE(a != nullptr);
    CHECK(std::string(a->key) == "MaxTagSize");
    CHECK(ag4::find_option(std::string_view("MaxTagSize")) == a);
    CHECK(ag4::find_option(std::string_view("maxtagsize")) == nullptr);  // keys are case-sensitive
    CHECK(ag4::find_option(0) == nullptr);
    CHECK(ag4::find_option(9999) == nullptr);
    CHECK(ag4::find_option(std::string_view("")) == nullptr);
    CHECK(&ag4::all_options()[ag4::option_index(*a)] == a);
}

TEST_CASE("option table: defaults are those of concept chapter 5.3") {
    // Written down independently of the table: the values of the concept.
    constexpr int64_t MiB = 1024 * 1024;
    const bool is32 = sizeof(void*) == 4;
    const std::vector<std::pair<int32_t, int64_t>> defaults = {
        {AG4_OPT_MAX_TAG_SIZE, (is32 ? 64 : 256) * MiB}, {AG4_OPT_MAX_PICTURE_SIZE, 64 * MiB},
        {AG4_OPT_MAX_PICTURES_PER_FILE, 256}, {AG4_OPT_MAX_TAGS_PER_FILE, 32}, {AG4_OPT_MAX_ITEMS_PER_TAG, 65536},
        {AG4_OPT_MAX_DECOMPRESSED_PER_TAG, 64 * MiB}, {AG4_OPT_MAX_NESTING_DEPTH, 64}, {AG4_OPT_MAX_CHAPTER_NODES, 10000},
        {AG4_OPT_MAX_MEMORY_PER_HANDLE, (is32 ? 128 : 512) * MiB}, {AG4_OPT_MAX_SCAN_WITHOUT_STRUCTURE, 1 * MiB},
        {AG4_OPT_MAX_SCAN_BYTES_PER_ANALYSIS, 16 * MiB}, {AG4_OPT_MAX_MP4_SAMPLE_RANGES, 10000000},
        {AG4_OPT_MAX_OGG_PAGES, 10000000}, {AG4_OPT_CANCEL_AFTER_MS, 0},
        {AG4_OPT_LINKS, AG4_LINKS_OFF}, {AG4_OPT_MAX_LINKED_FILE_SIZE, 64 * MiB},
        {AG4_OPT_TEXT_FALLBACK, AG4_TEXT_FALLBACK_WINDOWS1252}, {AG4_OPT_EXACT_FRAME_SCAN, 0},
        {AG4_OPT_WRITE, AG4_WRITE_AUTO}, {AG4_OPT_SECONDARY_TAGS, AG4_SECONDARY_SYNC_EXISTING}, {AG4_OPT_ID3V2_VERSION, 3},
        {AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_UTF16}, {AG4_OPT_PADDING_ID3V2, 4096}, {AG4_OPT_PADDING_MP4, 4096},
        {AG4_OPT_PADDING_FLAC, 4096}, {AG4_OPT_PADDING_ASF, 4096}, {AG4_OPT_PADDING_OPUS_TAGS, 0},
        {AG4_OPT_MAX_PADDING, 16 * MiB}, {AG4_OPT_VERIFY, AG4_VERIFY_FULL}, {AG4_OPT_SYNC_TO_DISK, 1},
        {AG4_OPT_KEEP_MODIFICATION_TIME, 0}, {AG4_OPT_ALLOW_BREAKING_HARD_LINKS, 0}, {AG4_OPT_LOCK_TIMEOUT_MS, 0},
        {AG4_OPT_ALIGN_FOR_BLOCK_CLONING, 0}, {AG4_OPT_PADDING_RIFF, 4096},
        {AG4_OPT_READ_BLOCK_SIZE, 16 * 1024}, {AG4_OPT_COPY_BLOCK_SIZE, 1 * MiB},
        {AG4_OPT_USE_BLOCK_CLONING, 0}, {AG4_OPT_BATCH_THREADS, 0}, {AG4_OPT_DIGEST_ALGORITHM, AG4_DIGEST_MD5},
        {AG4_OPT_LOG_LEVEL, AG4_LOG_OFF},
    };
    CHECK(defaults.size() + 37 == ag4::kOptionCount);  // + LinkBaseDirectory and the 36 lists of the tag rules (strings, default empty)
    for (const auto& [id, expected] : defaults) {
        const ag4::OptionInfo* o = ag4::find_option(id);
        REQUIRE(o != nullptr);
        INFO(o->key);
        CHECK(o->def == expected);
    }
    const ag4::OptionInfo* dir = ag4::find_option(AG4_OPT_LINK_BASE_DIRECTORY);
    REQUIRE(dir != nullptr);
    CHECK(dir->type == ag4::OptionType::String);
}

TEST_CASE("check_value: the edges of every integer option's range, booleans and enums") {
    for (const ag4::OptionInfo& o : ag4::all_options()) {
        if (o.type != ag4::OptionType::Int) continue;
        INFO(o.key);
        CHECK(ag4::check_value(o, o.min).empty());
        CHECK(ag4::check_value(o, o.max).empty());
        CHECK_FALSE(ag4::check_value(o, o.min - 1).empty());
        CHECK_FALSE(ag4::check_value(o, o.max + 1).empty());
    }
    const ag4::OptionInfo* maxtag = ag4::find_option(AG4_OPT_MAX_TAG_SIZE);
    CHECK(ag4::check_value(*maxtag, 1023) == "MaxTagSize must be in 1024..4294967295");

    const ag4::OptionInfo* sync = ag4::find_option(AG4_OPT_SYNC_TO_DISK);
    CHECK(ag4::check_value(*sync, 0).empty());
    CHECK(ag4::check_value(*sync, 1).empty());
    CHECK(ag4::check_value(*sync, 2) == "SyncToDisk must be 0 or 1");

    const ag4::OptionInfo* write = ag4::find_option(AG4_OPT_WRITE);
    CHECK(ag4::check_value(*write, AG4_WRITE_IN_PLACE_ONLY).empty());
    CHECK_FALSE(ag4::check_value(*write, 0).empty());
    CHECK_FALSE(ag4::check_value(*write, 4).empty());
    CHECK(std::string(ag4::enum_name(*write, AG4_WRITE_ALWAYS_REBUILD)) == "AlwaysRebuild");
    CHECK(ag4::enum_name(*write, 9) == nullptr);

    const ag4::OptionInfo* digest = ag4::find_option(AG4_OPT_DIGEST_ALGORITHM);
    CHECK_FALSE(ag4::check_value(*digest, AG4_DIGEST_FROM_CONFIG).empty());  // "from the configuration" is not a configuration value

    const ag4::OptionInfo* dir = ag4::find_option(AG4_OPT_LINK_BASE_DIRECTORY);
    CHECK_FALSE(ag4::check_value(*dir, 0).empty());  // a string option has no integer value
}

TEST_CASE("option table: the ranges of the proposal") {
    const auto range = [](int32_t id) {
        const auto* o = ag4::find_option(id);
        return std::pair<int64_t, int64_t>{o->min, o->max};
    };
    CHECK(range(AG4_OPT_MAX_TAG_SIZE) == std::pair<int64_t, int64_t>{1024, 4294967295LL});
    CHECK(range(AG4_OPT_MAX_NESTING_DEPTH) == std::pair<int64_t, int64_t>{1, 256});
    CHECK(range(AG4_OPT_ID3V2_VERSION) == std::pair<int64_t, int64_t>{3, 4});
    CHECK(range(AG4_OPT_PADDING_MP4) == std::pair<int64_t, int64_t>{0, 1073741824});
    CHECK(range(AG4_OPT_MAX_PADDING) == std::pair<int64_t, int64_t>{0, 1073741824});
    CHECK(range(AG4_OPT_READ_BLOCK_SIZE) == std::pair<int64_t, int64_t>{512, 16777216});
    CHECK(range(AG4_OPT_COPY_BLOCK_SIZE) == std::pair<int64_t, int64_t>{4096, 268435456});
    CHECK(range(AG4_OPT_BATCH_THREADS) == std::pair<int64_t, int64_t>{0, 1024});
}
