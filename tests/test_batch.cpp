// SPDX-License-Identifier: LGPL-2.1-or-later
// The batch analysis (concept 4.5): the results in the order of the paths with the statuses of ag4_open, the same results for every number of
// threads, the progress on the calling thread, cancellation by the callback and by CancelAfterMs.
#include "catch2/catch_amalgamated.hpp"

#include "session/batch.hpp"
#include "session/call_context.hpp"
#include "support/memory_io.hpp"
#include "support/tempdir.hpp"

#include <ag4/ag4.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace testsupport;
namespace fs = std::filesystem;

namespace {

const char* const kFixtures[] = {"tagged.mp3",   "with_cover.mp3",  "id3v1_only.mp3",  "id3v23_comm.mp3",
                                 "id3v24_comm.mp3", "no_tags_cbr.mp3", "no_tags_xing.mp3", "mono_22k.mp3"};

std::vector<std::byte> fixture(const std::string& name) {
    std::ifstream in(std::string(AG4_TEST_DATA_DIR) + "/mp3/" + name, std::ios::binary);
    std::vector<char> c((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::byte> b(c.size());
    for (size_t i = 0; i < c.size(); ++i) b[i] = static_cast<std::byte>(c[i]);
    return b;
}

// A list of 40 paths: copies of the fixtures, a missing path, a directory and a text file named .flac, at known indexes.
struct Batch {
    TempDir dir;
    std::vector<std::string> paths;
    std::vector<ag4_status> expected;
    Batch() {
        fs::create_directory(dir.path() / "a directory");
        write_file(dir.path() / "text.flac", std::vector<std::byte>(100, std::byte{'x'}));
        for (int i = 0; i < 40; ++i) {
            if (i == 7) {
                paths.push_back(utf8(dir.path() / "missing.mp3"));
                expected.push_back(AG4_NOT_FOUND);
            } else if (i == 19) {
                paths.push_back(utf8(dir.path() / "a directory"));
                expected.push_back(AG4_NOT_REGULAR_FILE);
            } else if (i == 33) {
                paths.push_back(utf8(dir.path() / "text.flac"));
                expected.push_back(AG4_UNSUPPORTED_FORMAT);
            } else {
                const fs::path p = dir.path() / (std::to_string(i) + "-" + kFixtures[i % 8]);
                write_file(p, fixture(kFixtures[i % 8]));
                paths.push_back(utf8(p));
                expected.push_back(AG4_OK);
            }
        }
    }
    std::vector<const char*> c_paths() const {
        std::vector<const char*> r;
        for (const std::string& p : paths) r.push_back(p.c_str());
        return r;
    }
};

struct Props {
    int32_t sample_rate, channels, bitrate;
    int64_t samples, audio_start, audio_end;
    bool operator==(const Props&) const = default;
};

Props props(const ag4_file* f) {
    ag4_audio_properties p{};
    p.struct_size = sizeof p;
    REQUIRE(ag4_get_audio_properties(f, &p, nullptr) == AG4_OK);
    return {p.sample_rate, p.channels, p.bitrate_nominal, p.samples, p.audio_start, p.audio_end};
}

struct Progress {
    std::vector<std::pair<int64_t, int64_t>> calls;
    std::set<std::thread::id> threads;
    int cancel_at = 0;          // the call (1-based) that returns non-zero, 0 = never
    int sleep_ms = 0;
};

int32_t AG4_CALL on_progress(void* user, int64_t done, int64_t total) {
    auto* p = static_cast<Progress*>(user);
    p->calls.emplace_back(done, total);
    p->threads.insert(std::this_thread::get_id());
    if (p->sleep_ms) std::this_thread::sleep_for(std::chrono::milliseconds(p->sleep_ms));
    return p->cancel_at != 0 && static_cast<int>(p->calls.size()) == p->cancel_at ? 1 : 0;
}

ag4_call_options options_with(Progress& p, const ag4_config* config = nullptr) {
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.progress = &on_progress;
    o.user = &p;
    o.config = config;
    return o;
}

}  // namespace

TEST_CASE("batch: the results in the order of the paths, the statuses of ag4_open, the same for every number of threads") {
    Batch b;
    const std::vector<const char*> paths = b.c_paths();
    for (const int32_t threads : {0, 1, 2, 3, 8, 64}) {
        INFO(threads);
        ag4::CallContext context(nullptr);
        ag4::BatchOutcome out = ag4::run_batch(paths.data(), static_cast<int32_t>(paths.size()), threads, context);
        CHECK_FALSE(out.cancelled);
        REQUIRE(out.results.size() == paths.size());
        for (size_t i = 0; i < paths.size(); ++i) {
            INFO(i);
            CHECK(out.results[i].status == b.expected[i]);
            CHECK((out.results[i].file != nullptr) == (b.expected[i] == AG4_OK));
            if (out.results[i].file) {
                ag4_file* single = nullptr;
                REQUIRE(ag4_open(paths[i], nullptr, &single, nullptr) == AG4_OK);
                CHECK(props(out.results[i].file.get()) == props(single));
                ag4_close(single);
            }
        }
    }
}

TEST_CASE("batch: a null path is InvalidArgument at its index") {
    Batch b;
    std::vector<const char*> paths = b.c_paths();
    paths[3] = nullptr;
    ag4::CallContext context(nullptr);
    const ag4::BatchOutcome out = ag4::run_batch(paths.data(), static_cast<int32_t>(paths.size()), 4, context);
    CHECK(out.results[3].status == AG4_INVALID_ARGUMENT);
    CHECK(out.results[2].status == AG4_OK);
    CHECK(out.results[4].status == AG4_OK);
}

TEST_CASE("batch: progress after every file, on the calling thread") {
    Batch b;
    const std::vector<const char*> paths = b.c_paths();
    Progress p;
    const ag4_call_options o = options_with(p);
    ag4::CallContext context(&o);
    const ag4::BatchOutcome out = ag4::run_batch(paths.data(), static_cast<int32_t>(paths.size()), 8, context);
    CHECK_FALSE(out.cancelled);
    REQUIRE(p.calls.size() == paths.size() + 1);
    for (size_t i = 0; i < p.calls.size(); ++i) {
        CHECK(p.calls[i].first == static_cast<int64_t>(i));
        CHECK(p.calls[i].second == static_cast<int64_t>(paths.size()));
    }
    CHECK(p.threads == std::set<std::thread::id>{std::this_thread::get_id()});
}

TEST_CASE("batch: cancelled by the progress callback") {
    // The 40 paths 500 times: the workers would need about a second for all of them, far longer than the calling thread takes to wake up
    // and report five files.  With the 40 paths alone, two workers on a slow CI runner finished every file before the fifth report, and
    // no file was left to be cancelled (CI run 38082271428).
    Batch b;
    const std::vector<const char*> once = b.c_paths();
    std::vector<const char*> paths;
    std::vector<ag4_status> expected;
    for (int k = 0; k < 500; ++k) {
        paths.insert(paths.end(), once.begin(), once.end());
        expected.insert(expected.end(), b.expected.begin(), b.expected.end());
    }
    Progress p;
    p.cancel_at = 5;   // after the fourth finished file
    const ag4_call_options o = options_with(p);
    ag4::CallContext context(&o);
    const ag4::BatchOutcome out = ag4::run_batch(paths.data(), static_cast<int32_t>(paths.size()), 2, context);
    CHECK(out.cancelled);
    CHECK(p.calls.size() == 5);
    int ok = 0, cancelled = 0;
    for (size_t i = 0; i < paths.size(); ++i) {
        const ag4_status s = out.results[i].status;
        if (s == AG4_OK) ++ok;
        if (s == AG4_CANCELLED) ++cancelled;
        CHECK((s == expected[i] || s == AG4_CANCELLED));   // a file is finished with its own status or was not started
        CHECK((out.results[i].file != nullptr) == (s == AG4_OK));
    }
    CHECK(ok >= 4);
    CHECK(cancelled > 0);
}

TEST_CASE("batch: cancelled at the first report, before any file is started") {
    Batch b;
    const std::vector<const char*> paths = b.c_paths();
    Progress p;
    p.cancel_at = 1;   // progress(0, count) comes before the workers start: the outcome does not depend on timing
    const ag4_call_options o = options_with(p);
    ag4::CallContext context(&o);
    const ag4::BatchOutcome out = ag4::run_batch(paths.data(), static_cast<int32_t>(paths.size()), 2, context);
    CHECK(out.cancelled);
    CHECK(p.calls.size() == 1);
    for (const ag4::BatchResult& r : out.results) {
        CHECK(r.status == AG4_CANCELLED);
        CHECK(r.file == nullptr);
    }
}

TEST_CASE("batch: cancelled by CancelAfterMs") {
    Batch b;
    const std::vector<const char*> paths = b.c_paths();
    ag4_config* c = nullptr;
    REQUIRE(ag4_config_create(&c, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(c, AG4_OPT_CANCEL_AFTER_MS, 1, nullptr) == AG4_OK);
    Progress p;
    p.sleep_ms = 5;
    const ag4_call_options o = options_with(p, c);
    ag4::CallContext context(&o);
    ag4_config_free(c);
    const ag4::BatchOutcome out = ag4::run_batch(paths.data(), static_cast<int32_t>(paths.size()), 1, context);
    CHECK(out.cancelled);
    CHECK(p.calls.size() < paths.size() + 1);
}

TEST_CASE("batch: an empty list reports (0, 0) and starts nothing") {
    Progress p;
    const ag4_call_options o = options_with(p);
    ag4::CallContext context(&o);
    const ag4::BatchOutcome out = ag4::run_batch(nullptr, 0, 8, context);
    CHECK_FALSE(out.cancelled);
    CHECK(out.results.empty());
    REQUIRE(p.calls.size() == 1);
    CHECK(p.calls[0] == std::pair<int64_t, int64_t>{0, 0});
}

TEST_CASE("batch: 200 files on 8 threads (the TSan build checks the workers)") {
    TempDir dir;
    std::vector<std::string> paths;
    for (int i = 0; i < 200; ++i) {
        const fs::path p = dir.path() / (std::to_string(i) + ".mp3");
        write_file(p, fixture(kFixtures[i % 8]));
        paths.push_back(utf8(p));
    }
    std::vector<const char*> c_paths;
    for (const std::string& s : paths) c_paths.push_back(s.c_str());
    ag4::CallContext context(nullptr);
    const ag4::BatchOutcome out = ag4::run_batch(c_paths.data(), 200, 8, context);
    for (const ag4::BatchResult& r : out.results) CHECK(r.status == AG4_OK);
}

TEST_CASE("ag4_batch_analyze: the return value, the arrays, the handles") {
    Batch b;
    const std::vector<const char*> paths = b.c_paths();
    const int32_t n = static_cast<int32_t>(paths.size());
    std::vector<ag4_file*> files(paths.size(), nullptr);
    std::vector<ag4_status> statuses(paths.size(), 12345);
    ag4_error* err = nullptr;
    CHECK(ag4_batch_analyze(paths.data(), n, nullptr, files.data(), statuses.data(), &err) == AG4_OK_WITH_WARNINGS);   // three paths fail
    REQUIRE(err != nullptr);
    ag4_error_free(err);
    for (size_t i = 0; i < paths.size(); ++i) {
        INFO(i);
        CHECK(statuses[i] == b.expected[i]);
        CHECK((files[i] != nullptr) == (b.expected[i] == AG4_OK));
        CHECK(ag4_close(files[i]) == AG4_OK);
    }

    // only files that can be analyzed: Ok
    std::vector<const char*> good;
    for (size_t i = 0; i < paths.size(); ++i)
        if (b.expected[i] == AG4_OK) good.push_back(paths[i]);
    std::vector<ag4_file*> good_files(good.size(), nullptr);
    std::vector<ag4_status> good_statuses(good.size(), 12345);
    CHECK(ag4_batch_analyze(good.data(), static_cast<int32_t>(good.size()), nullptr, good_files.data(), good_statuses.data(), nullptr) == AG4_OK);
    for (size_t i = 0; i < good.size(); ++i) {
        CHECK(good_statuses[i] == AG4_OK);
        CHECK(ag4_close(good_files[i]) == AG4_OK);
    }

    // cancelled: Cancelled with an error object, finished handles kept
    Progress p;
    p.cancel_at = 3;
    const ag4_call_options o = options_with(p);
    CHECK(ag4_batch_analyze(good.data(), static_cast<int32_t>(good.size()), &o, good_files.data(), good_statuses.data(), &err) == AG4_CANCELLED);
    REQUIRE(err != nullptr);
    ag4_error_free(err);
    int kept = 0;
    for (size_t i = 0; i < good.size(); ++i) {
        CHECK((good_statuses[i] == AG4_OK || good_statuses[i] == AG4_CANCELLED));
        CHECK((good_files[i] != nullptr) == (good_statuses[i] == AG4_OK));
        if (good_files[i]) ++kept;
        CHECK(ag4_close(good_files[i]) == AG4_OK);
    }
    CHECK(kept >= 2);
}

TEST_CASE("ag4_batch_analyze: wrong arguments leave the arrays untouched") {
    Batch b;
    const std::vector<const char*> paths = b.c_paths();
    ag4_file* sentinel = reinterpret_cast<ag4_file*>(static_cast<uintptr_t>(0x1234));
    std::vector<ag4_file*> files(paths.size(), sentinel);
    std::vector<ag4_status> statuses(paths.size(), 12345);
    auto untouched = [&] {
        for (size_t i = 0; i < paths.size(); ++i) {
            if (files[i] != sentinel || statuses[i] != 12345) return false;
        }
        return true;
    };
    CHECK(ag4_batch_analyze(paths.data(), -1, nullptr, files.data(), statuses.data(), nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_batch_analyze(nullptr, 2, nullptr, files.data(), statuses.data(), nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_batch_analyze(paths.data(), 2, nullptr, nullptr, statuses.data(), nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_batch_analyze(paths.data(), 2, nullptr, files.data(), nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    ag4_call_options small{};
    small.struct_size = sizeof small - 1;
    CHECK(ag4_batch_analyze(paths.data(), 2, &small, files.data(), statuses.data(), nullptr) == AG4_INVALID_ARGUMENT);
    MemoryStream s;
    const ag4_io io = memory_io(s, "mp3");
    ag4_call_options with_io{};
    with_io.struct_size = sizeof with_io;
    with_io.io = &io;
    CHECK(ag4_batch_analyze(paths.data(), 2, &with_io, files.data(), statuses.data(), nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(untouched());
    CHECK(ag4_batch_analyze(nullptr, 0, nullptr, nullptr, nullptr, nullptr) == AG4_OK);
}

TEST_CASE("ag4_batch_analyze: BatchThreads of the call's configuration") {
    Batch b;
    const std::vector<const char*> paths = b.c_paths();
    for (const int64_t threads : {int64_t{1}, int64_t{4}}) {
        ag4_config* c = nullptr;
        REQUIRE(ag4_config_create(&c, nullptr) == AG4_OK);
        REQUIRE(ag4_config_set_int(c, AG4_OPT_BATCH_THREADS, threads, nullptr) == AG4_OK);
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.config = c;
        std::vector<ag4_file*> files(paths.size(), nullptr);
        std::vector<ag4_status> statuses(paths.size(), 12345);
        CHECK(ag4_batch_analyze(paths.data(), static_cast<int32_t>(paths.size()), &o, files.data(), statuses.data(), nullptr) == AG4_OK_WITH_WARNINGS);
        ag4_config_free(c);
        for (size_t i = 0; i < paths.size(); ++i) {
            CHECK(statuses[i] == b.expected[i]);
            ag4_close(files[i]);
        }
    }
}
