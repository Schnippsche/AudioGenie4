// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "config/config.hpp"

#include <ag4/ag4.h>

#include <atomic>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

struct Config {
    ag4_config* c = nullptr;
    Config() { REQUIRE(ag4_config_create(&c, nullptr) == AG4_OK); }
    ~Config() { ag4_config_free(c); }
    Config(const Config&) = delete;
    Config& operator=(const Config&) = delete;
};

std::string message_of(ag4_error* e) {
    int32_t needed = 0;
    ag4_error_message(e, nullptr, 0, &needed);
    std::string text(static_cast<size_t>(needed), '\0');
    ag4_error_message(e, text.data(), needed, &needed);
    text.pop_back();
    return text;
}

void AG4_CALL log_sink(void*, int32_t, const char*) {}

}  // namespace

TEST_CASE("config api: create gives the defaults, free accepts NULL") {
    Config cfg;
    int64_t v = 0;
    REQUIRE(ag4_config_get_int(cfg.c, AG4_OPT_MAX_NESTING_DEPTH, &v, nullptr) == AG4_OK);
    CHECK(v == 64);
    CHECK(ag4_config_free(nullptr) == AG4_OK);
    CHECK(ag4_config_create(nullptr, nullptr) == AG4_INVALID_ARGUMENT);
}

TEST_CASE("config api: set_int and get_int, refusals come with an error object") {
    Config cfg;
    REQUIRE(ag4_config_set_int(cfg.c, AG4_OPT_BATCH_THREADS, 6, nullptr) == AG4_OK);
    int64_t v = 0;
    REQUIRE(ag4_config_get_int(cfg.c, AG4_OPT_BATCH_THREADS, &v, nullptr) == AG4_OK);
    CHECK(v == 6);

    ag4_error* err = nullptr;
    CHECK(ag4_config_set_int(cfg.c, AG4_OPT_BATCH_THREADS, 5000, &err) == AG4_INVALID_ARGUMENT);
    REQUIRE(err != nullptr);
    CHECK(message_of(err) == "BatchThreads must be in 0..1024");
    ag4_error_free(err);
    REQUIRE(ag4_config_get_int(cfg.c, AG4_OPT_BATCH_THREADS, &v, nullptr) == AG4_OK);
    CHECK(v == 6);  // unchanged

    CHECK(ag4_config_set_int(cfg.c, 12345, 1, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_config_set_int(nullptr, AG4_OPT_BATCH_THREADS, 1, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_config_get_int(cfg.c, AG4_OPT_BATCH_THREADS, nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_config_get_int(nullptr, AG4_OPT_BATCH_THREADS, &v, nullptr) == AG4_INVALID_ARGUMENT);
}

TEST_CASE("config api: the Id3v2 combination is refused through the API too") {
    Config cfg;
    ag4_error* err = nullptr;
    CHECK(ag4_config_set_int(cfg.c, AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_UTF8, &err) == AG4_INVALID_ARGUMENT);
    REQUIRE(err != nullptr);
    CHECK(message_of(err) == "Id3v2Encoding Utf8 needs Id3v2Version 4");
    ag4_error_free(err);
    CHECK(ag4_config_set_int(cfg.c, AG4_OPT_ID3V2_VERSION, 4, nullptr) == AG4_OK);
    CHECK(ag4_config_set_int(cfg.c, AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_UTF8, nullptr) == AG4_OK);
}

TEST_CASE("config api: strings follow the size-query protocol") {
    Config cfg;
    int32_t needed = 0;
    REQUIRE(ag4_config_get_string(cfg.c, AG4_OPT_LINK_BASE_DIRECTORY, nullptr, 0, &needed, nullptr) == AG4_OK);
    CHECK(needed == 1);  // empty string

    REQUIRE(ag4_config_set_string(cfg.c, AG4_OPT_LINK_BASE_DIRECTORY, "D:\\Music", nullptr) == AG4_OK);
    REQUIRE(ag4_config_get_string(cfg.c, AG4_OPT_LINK_BASE_DIRECTORY, nullptr, 0, &needed, nullptr) == AG4_OK);
    CHECK(needed == 9);
    char small[4];
    std::memset(small, 'x', sizeof small);
    CHECK(ag4_config_get_string(cfg.c, AG4_OPT_LINK_BASE_DIRECTORY, small, 4, &needed, nullptr) == AG4_BUFFER_TOO_SMALL);
    CHECK(small[0] == 'x');
    char buf[16];
    REQUIRE(ag4_config_get_string(cfg.c, AG4_OPT_LINK_BASE_DIRECTORY, buf, 16, &needed, nullptr) == AG4_OK);
    CHECK(std::string(buf) == "D:\\Music");

    CHECK(ag4_config_set_string(cfg.c, AG4_OPT_LINK_BASE_DIRECTORY, nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_config_set_string(cfg.c, AG4_OPT_MAX_TAG_SIZE, "x", nullptr) == AG4_INVALID_ARGUMENT);
}

TEST_CASE("config api: load applies text, reports unknown keys as warnings, refuses bad text") {
    Config cfg;
    const char* text = "BatchThreads = 3\nBogus = 1\n";
    ag4_error* err = nullptr;
    CHECK(ag4_config_load(cfg.c, text, -1, &err) == AG4_OK_WITH_WARNINGS);
    REQUIRE(err != nullptr);
    ag4_error_info info{};
    info.struct_size = sizeof info;
    REQUIRE(ag4_error_get(err, &info) == AG4_OK);
    CHECK(info.warning_count == 1);
    char buf[64];
    int32_t needed = 0;
    REQUIRE(ag4_error_warning(err, 0, buf, 64, &needed) == AG4_OK);
    CHECK(std::string(buf) == "line 2: unknown key 'Bogus'");
    ag4_error_free(err);
    int64_t v = 0;
    REQUIRE(ag4_config_get_int(cfg.c, AG4_OPT_BATCH_THREADS, &v, nullptr) == AG4_OK);
    CHECK(v == 3);

    CHECK(ag4_config_load(cfg.c, "BatchThreads = 9\nWrite = Nope\n", -1, &err) == AG4_INVALID_ARGUMENT);
    REQUIRE(err != nullptr);
    CHECK(message_of(err) == "line 2: Write needs one of Auto, AlwaysRebuild, InPlaceOnly, got 'Nope'");
    ag4_error_free(err);
    REQUIRE(ag4_config_get_int(cfg.c, AG4_OPT_BATCH_THREADS, &v, nullptr) == AG4_OK);
    CHECK(v == 3);  // the failed load changed nothing

    // explicit length: only the first line is read
    CHECK(ag4_config_load(cfg.c, "BatchThreads = 5\nBatchThreads = 6\n", 17, nullptr) == AG4_OK);
    REQUIRE(ag4_config_get_int(cfg.c, AG4_OPT_BATCH_THREADS, &v, nullptr) == AG4_OK);
    CHECK(v == 5);
    CHECK(ag4_config_load(cfg.c, nullptr, 0, nullptr) == AG4_OK);  // empty text
    CHECK(ag4_config_load(cfg.c, nullptr, 5, nullptr) == AG4_INVALID_ARGUMENT);
}

TEST_CASE("config api: save and load round trip through two objects") {
    Config a;
    Config b;
    REQUIRE(ag4_config_set_int(a.c, AG4_OPT_MAX_OGG_PAGES, 777, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_string(a.c, AG4_OPT_LINK_BASE_DIRECTORY, "/x y", nullptr) == AG4_OK);
    int32_t needed = 0;
    REQUIRE(ag4_config_save(a.c, nullptr, 0, &needed, nullptr) == AG4_OK);
    std::string text(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_config_save(a.c, text.data(), needed, &needed, nullptr) == AG4_OK);
    text.pop_back();
    REQUIRE(ag4_config_load(b.c, text.c_str(), static_cast<int32_t>(text.size()), nullptr) == AG4_OK);
    CHECK(ag4::snapshot(*a.c) == ag4::snapshot(*b.c));
    char tiny[8];
    CHECK(ag4_config_save(a.c, tiny, 8, &needed, nullptr) == AG4_BUFFER_TOO_SMALL);
}

TEST_CASE("config api: the log callback is stored and part of the snapshot") {
    Config cfg;
    int marker = 0;
    REQUIRE(ag4_config_set_log_callback(cfg.c, &log_sink, &marker, nullptr) == AG4_OK);
    const ag4::ConfigValues snap = ag4::snapshot(*cfg.c);
    CHECK(snap.log.fn == &log_sink);
    CHECK(snap.log.user == &marker);
    REQUIRE(ag4_config_set_log_callback(cfg.c, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(ag4::snapshot(*cfg.c).log.fn == nullptr);
    CHECK(snap.log.fn == &log_sink);  // the snapshot does not follow
}

TEST_CASE("config api: a snapshot is independent of later changes") {
    Config cfg;
    REQUIRE(ag4_config_set_int(cfg.c, AG4_OPT_MAX_NESTING_DEPTH, 10, nullptr) == AG4_OK);
    const ag4::ConfigValues snap = ag4::snapshot(*cfg.c);
    REQUIRE(ag4_config_set_int(cfg.c, AG4_OPT_MAX_NESTING_DEPTH, 20, nullptr) == AG4_OK);
    CHECK(snap.limits().max_nesting_depth == 10);
    CHECK(ag4::snapshot(*cfg.c).limits().max_nesting_depth == 20);
}

TEST_CASE("config api: concurrent use of one object is safe and combinations stay atomic") {
    Config cfg;
    std::atomic<bool> stop{false};
    std::atomic<int> invalid_snapshots{0};
    std::atomic<int> failed_calls{0};

    // Writers: each owns one option and checks that its own value always reads back.
    const int32_t options[] = {AG4_OPT_BATCH_THREADS, AG4_OPT_LOCK_TIMEOUT_MS, AG4_OPT_READ_BLOCK_SIZE, AG4_OPT_COPY_BLOCK_SIZE};
    const int64_t bases[] = {100, 5000, 10000, 8192};  // each inside the range of its option
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < 2000; ++i) {
                const int64_t value = bases[t] + (i % 50);
                if (ag4_config_set_int(cfg.c, options[t], value, nullptr) != AG4_OK) ++failed_calls;
                int64_t back = 0;
                if (ag4_config_get_int(cfg.c, options[t], &back, nullptr) != AG4_OK || back != value) ++failed_calls;
            }
        });
    }
    // A toggler switches between two valid combinations with one atomic load each.
    threads.emplace_back([&] {
        for (int i = 0; i < 2000; ++i) {
            const char* text = (i % 2) ? "Id3v2Version = 4\nId3v2Encoding = Utf8\n" : "Id3v2Encoding = Utf16\nId3v2Version = 3\n";
            if (ag4_config_load(cfg.c, text, -1, nullptr) != AG4_OK) ++failed_calls;
        }
        stop = true;
    });
    // Readers: a snapshot must never show an invalid combination.
    for (int r = 0; r < 3; ++r) {
        threads.emplace_back([&] {
            while (!stop) {
                try {
                    ag4::snapshot(*cfg.c).validate();
                } catch (...) {
                    ++invalid_snapshots;
                }
            }
        });
    }
    for (std::thread& th : threads) th.join();
    CHECK(failed_calls == 0);
    CHECK(invalid_snapshots == 0);
}
