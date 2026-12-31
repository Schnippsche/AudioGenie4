// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "config/values.hpp"
#include "core/enums.hpp"
#include "core/limits.hpp"

#include <stdexcept>
#include <string>

namespace {

template <class F>
ag4::Failure failure_of(F&& f) {
    try {
        f();
    } catch (const ag4::Failure& x) {
        return x;
    }
    FAIL("no Failure was thrown");
    throw std::logic_error("unreachable");
}

}  // namespace

TEST_CASE("values: a new configuration has the defaults of the table") {
    const ag4::ConfigValues v;
    for (const ag4::OptionInfo& o : ag4::all_options()) {
        INFO(o.key);
        if (o.type == ag4::OptionType::String)
            CHECK(v.get_string(o.id).empty());
        else
            CHECK(v.get_int(o.id) == o.def);
    }
    CHECK(v.limits() == ag4::Limits::defaults());
    CHECK(v.log.fn == nullptr);
    CHECK_NOTHROW(v.validate());
}

TEST_CASE("values: set_int checks the range and leaves the value unchanged on refusal") {
    ag4::ConfigValues v;
    v.set_int(AG4_OPT_BATCH_THREADS, 8);
    CHECK(v.get_int(AG4_OPT_BATCH_THREADS) == 8);
    const ag4::Failure f = failure_of([&] { v.set_int(AG4_OPT_BATCH_THREADS, 1025); });
    CHECK(f.status() == AG4_INVALID_ARGUMENT);
    CHECK(std::string(f.what()) == "BatchThreads must be in 0..1024");
    CHECK(v.get_int(AG4_OPT_BATCH_THREADS) == 8);
    CHECK_NOTHROW(v.set_int(AG4_OPT_BATCH_THREADS, 1024));
    CHECK_NOTHROW(v.set_int(AG4_OPT_BATCH_THREADS, 0));
    CHECK_THROWS_AS(v.set_int(AG4_OPT_BATCH_THREADS, -1), ag4::Failure);
}

TEST_CASE("values: booleans and enums") {
    ag4::ConfigValues v;
    v.set_int(AG4_OPT_SYNC_TO_DISK, 0);
    CHECK(v.get_int(AG4_OPT_SYNC_TO_DISK) == 0);
    CHECK_THROWS_AS(v.set_int(AG4_OPT_SYNC_TO_DISK, 2), ag4::Failure);
    v.set_int(AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD);
    CHECK(v.get_enum<ag4::WriteStrategy>(AG4_OPT_WRITE) == ag4::WriteStrategy::AlwaysRebuild);
    CHECK_THROWS_AS(v.set_int(AG4_OPT_WRITE, 4), ag4::Failure);
    CHECK(v.get_enum<ag4::WriteStrategy>(AG4_OPT_WRITE) == ag4::WriteStrategy::AlwaysRebuild);
    CHECK_THROWS_AS(v.set_int(AG4_OPT_DIGEST_ALGORITHM, AG4_DIGEST_FROM_CONFIG), ag4::Failure);
}

TEST_CASE("values: unknown options and wrong kinds are refused") {
    ag4::ConfigValues v;
    CHECK(failure_of([&] { (void)v.get_int(9999); }).status() == AG4_INVALID_ARGUMENT);
    CHECK(failure_of([&] { v.set_int(0, 1); }).status() == AG4_INVALID_ARGUMENT);
    CHECK_THROWS_AS((void)v.get_int(AG4_OPT_LINK_BASE_DIRECTORY), ag4::Failure);  // string option
    CHECK_THROWS_AS(v.set_int(AG4_OPT_LINK_BASE_DIRECTORY, 1), ag4::Failure);
    CHECK_THROWS_AS((void)v.get_string(AG4_OPT_MAX_TAG_SIZE), ag4::Failure);  // integer option
    CHECK_THROWS_AS(v.set_string(AG4_OPT_MAX_TAG_SIZE, "x"), ag4::Failure);
}

TEST_CASE("values: strings") {
    ag4::ConfigValues v;
    v.set_string(AG4_OPT_LINK_BASE_DIRECTORY, "D:\\Music\\Cover");
    CHECK(v.get_string(AG4_OPT_LINK_BASE_DIRECTORY) == "D:\\Music\\Cover");
    v.set_string(AG4_OPT_LINK_BASE_DIRECTORY, "");
    CHECK(v.get_string(AG4_OPT_LINK_BASE_DIRECTORY).empty());

    // refused: it would not survive a save/load round trip, or cannot be a C string
    CHECK_THROWS_AS(v.set_string(AG4_OPT_LINK_BASE_DIRECTORY, " leading"), ag4::Failure);
    CHECK_THROWS_AS(v.set_string(AG4_OPT_LINK_BASE_DIRECTORY, "trailing\t"), ag4::Failure);
    CHECK_THROWS_AS(v.set_string(AG4_OPT_LINK_BASE_DIRECTORY, "two\nlines"), ag4::Failure);
    CHECK_THROWS_AS(v.set_string(AG4_OPT_LINK_BASE_DIRECTORY, "cr\rhere"), ag4::Failure);
    CHECK_THROWS_AS(v.set_string(AG4_OPT_LINK_BASE_DIRECTORY, std::string("nul\0inside", 10)), ag4::Failure);
    CHECK_THROWS_AS(v.set_string(AG4_OPT_LINK_BASE_DIRECTORY, std::string(32768, 'a')), ag4::Failure);
    CHECK_NOTHROW(v.set_string(AG4_OPT_LINK_BASE_DIRECTORY, std::string(32767, 'a')));
}

TEST_CASE("values: Id3v2Encoding and Id3v2Version must fit together, checked on every set") {
    ag4::ConfigValues v;  // version 3, Utf16
    const ag4::Failure f = failure_of([&] { v.set_int(AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_UTF8); });
    CHECK(f.status() == AG4_INVALID_ARGUMENT);
    CHECK(std::string(f.what()) == "Id3v2Encoding Utf8 needs Id3v2Version 4");
    CHECK(v.get_int(AG4_OPT_ID3V2_ENCODING) == AG4_ID3V2_UTF16);  // unchanged
    CHECK_THROWS_AS(v.set_int(AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_UTF16BE), ag4::Failure);
    CHECK_NOTHROW(v.set_int(AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_LATIN1));  // allowed in v2.3

    v.set_int(AG4_OPT_ID3V2_VERSION, 4);
    CHECK_NOTHROW(v.set_int(AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_UTF8));
    CHECK_THROWS_AS(v.set_int(AG4_OPT_ID3V2_VERSION, 3), ag4::Failure);  // would leave (3, Utf8)
    CHECK(v.get_int(AG4_OPT_ID3V2_VERSION) == 4);
    v.set_int(AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_UTF16);
    CHECK_NOTHROW(v.set_int(AG4_OPT_ID3V2_VERSION, 3));
}

TEST_CASE("values: no padding may exceed MaxPadding") {
    ag4::ConfigValues v;  // paddings 4096, MaxPadding 16 MiB
    const ag4::Failure f = failure_of([&] { v.set_int(AG4_OPT_PADDING_MP4, 20 * 1024 * 1024); });
    CHECK(std::string(f.what()) == "PaddingMp4 of 20971520 exceeds MaxPadding of 16777216");
    CHECK(v.get_int(AG4_OPT_PADDING_MP4) == 4096);
    CHECK_THROWS_AS(v.set_int(AG4_OPT_MAX_PADDING, 1000), ag4::Failure);  // below the current paddings
    CHECK(v.get_int(AG4_OPT_MAX_PADDING) == 16 * 1024 * 1024);
    v.set_int(AG4_OPT_MAX_PADDING, 64 * 1024 * 1024);
    CHECK_NOTHROW(v.set_int(AG4_OPT_PADDING_MP4, 20 * 1024 * 1024));
}

TEST_CASE("values: assign_int skips the combination check, validate() finds it") {
    ag4::ConfigValues v;
    v.assign_int(AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_UTF8);  // (3, Utf8)
    CHECK_THROWS_AS(v.validate(), ag4::Failure);
    v.assign_int(AG4_OPT_ID3V2_VERSION, 4);
    CHECK_NOTHROW(v.validate());
    CHECK_THROWS_AS(v.assign_int(AG4_OPT_ID3V2_VERSION, 5), ag4::Failure);  // the range is still checked
}

TEST_CASE("values: limits() reflects the options") {
    ag4::ConfigValues v;
    v.set_int(AG4_OPT_MAX_NESTING_DEPTH, 10);
    v.set_int(AG4_OPT_MAX_OGG_PAGES, 5);
    v.set_int(AG4_OPT_MAX_TAG_SIZE, 4294967295LL);
    v.set_int(AG4_OPT_MAX_ITEMS_PER_TAG, 7);
    const ag4::Limits l = v.limits();
    CHECK(l.max_nesting_depth == 10);
    CHECK(l.max_ogg_pages == 5);
    CHECK(l.max_tag_size == 4294967295ULL);
    CHECK(l.max_items_per_tag == 7);
    CHECK(l.max_picture_size == ag4::Limits::defaults().max_picture_size);
}

TEST_CASE("values: a copy is independent (this is what ag4_open relies on)") {
    ag4::ConfigValues a;
    a.set_int(AG4_OPT_BATCH_THREADS, 2);
    a.set_string(AG4_OPT_LINK_BASE_DIRECTORY, "x");
    const ag4::ConfigValues b = a;
    CHECK(a == b);
    a.set_int(AG4_OPT_BATCH_THREADS, 3);
    a.set_string(AG4_OPT_LINK_BASE_DIRECTORY, "y");
    CHECK(b.get_int(AG4_OPT_BATCH_THREADS) == 2);
    CHECK(b.get_string(AG4_OPT_LINK_BASE_DIRECTORY) == "x");
    CHECK_FALSE(a == b);
}

TEST_CASE("values: the log sink is part of the copy") {
    ag4::ConfigValues a;
    int marker = 0;
    a.log.fn = reinterpret_cast<ag4_log_fn>(0x1234);
    a.log.user = &marker;
    const ag4::ConfigValues b = a;
    CHECK(b.log.fn == a.log.fn);
    CHECK(b.log.user == &marker);
}
