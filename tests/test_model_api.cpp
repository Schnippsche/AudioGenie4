// SPDX-License-Identifier: LGPL-2.1-or-later
// ag4_get_diagnostics and ag4_get_audio_ranges.  The expected ranges come from the builder, which knows where it put the frames.
#include "catch2/catch_amalgamated.hpp"

#include "support/id3v2_builder.hpp"
#include "support/memory_io.hpp"
#include "support/mpeg_builder.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace testsupport;
namespace mb = testsupport::mpegb;
namespace ib = id3v2_builder;

namespace {

struct Handle {
    ag4_file* file = nullptr;
    ~Handle() { ag4_close(file); }
};

ag4_call_options options_for(const ag4_io& io) {
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.io = &io;
    return o;
}

std::string diagnostics(const ag4_file* f) {
    int32_t needed = 0;
    REQUIRE(ag4_get_diagnostics(f, nullptr, 0, &needed, nullptr) == AG4_OK);
    std::string s(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_diagnostics(f, s.data(), needed, &needed, nullptr) == AG4_OK);
    s.resize(static_cast<size_t>(needed) - 1);
    return s;
}

std::vector<int64_t> ranges(const ag4_file* f) {
    int32_t count = 0;
    REQUIRE(ag4_get_audio_ranges(f, nullptr, nullptr, 0, &count, nullptr) == AG4_OK);
    std::vector<int64_t> pairs(2 * static_cast<size_t>(count));
    REQUIRE(ag4_get_audio_ranges(f, nullptr, pairs.data(), count, &count, nullptr) == AG4_OK);
    return pairs;
}

// Frames of a constant bit rate without a header: the analysis estimates their number from the size, the exact ranges need the walk.
mb::Bytes cbr_audio() { return mb::cbr(400, mb::FrameSpec{}); }

}  // namespace

TEST_CASE("ag4_get_diagnostics: one line per entry, empty for a clean file") {
    MemoryStream junk;
    const mb::Bytes tag = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'T'}), 0, 3));
    junk.data = mb::cat({tag, mb::junk(500), mb::cbr(40, mb::FrameSpec{})});
    const ag4_io io = memory_io(junk, "mp3");
    const ag4_call_options o = options_for(io);
    Handle h;
    REQUIRE(ag4_open(nullptr, &o, &h.file, nullptr) == AG4_OK);
    const std::string expected = "warning\t" + std::to_string(tag.size()) + "\taudio\t500 bytes in front of the first frame are not audio\n";
    CHECK(diagnostics(h.file) == expected);
    // the size-query protocol: a buffer one byte short is refused and left untouched
    int32_t needed = 0;
    std::string small(expected.size(), 'x');
    CHECK(ag4_get_diagnostics(h.file, small.data(), static_cast<int32_t>(expected.size()), &needed, nullptr) == AG4_BUFFER_TOO_SMALL);
    CHECK(needed == static_cast<int32_t>(expected.size()) + 1);
    CHECK(small == std::string(expected.size(), 'x'));

    MemoryStream clean;
    clean.data = mb::cbr(40, mb::FrameSpec{});
    const ag4_io io2 = memory_io(clean, "mp3");
    const ag4_call_options o2 = options_for(io2);
    Handle c;
    REQUIRE(ag4_open(nullptr, &o2, &c.file, nullptr) == AG4_OK);
    CHECK(diagnostics(c.file).empty());
    CHECK(ag4_get_diagnostics(nullptr, nullptr, 0, &needed, nullptr) == AG4_INVALID_ARGUMENT);
}

TEST_CASE("ag4_get_diagnostics: a capped list ends with the number of the others") {
    // 1,100 frames with an undefined text encoding: one warning each, the list keeps 1,000
    mb::Bytes frames;
    for (int i = 0; i < 1100; ++i) ib::put(frames, ib::frame("TIT2", ib::b({4, 'x'})));
    MemoryStream s;
    s.data = mb::cat({ib::tag_bytes(4, 0, frames), mb::cbr(40, mb::FrameSpec{})});
    const ag4_io io = memory_io(s, "mp3");
    const ag4_call_options o = options_for(io);
    Handle h;
    REQUIRE(ag4_open(nullptr, &o, &h.file, nullptr) == AG4_OK);
    const std::string d = diagnostics(h.file);
    CHECK(std::count(d.begin(), d.end(), '\n') == 1001);
    CHECK(d.substr(d.size() - 9) == "100 more\n");
    CHECK(d.substr(0, 8) == "warning\t");
}

TEST_CASE("ag4_get_audio_ranges: computed once by the walk, exact at once with a header") {
    const mb::Bytes tag = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'T'}), 0, 3));
    const mb::Bytes audio = cbr_audio();
    MemoryStream s;
    s.data = mb::cat({tag, audio, mb::id3v1()});
    const ag4_io io = memory_io(s, "mp3");
    const ag4_call_options o = options_for(io);
    Handle h;
    REQUIRE(ag4_open(nullptr, &o, &h.file, nullptr) == AG4_OK);
    const int reads_after_open = s.reads.load();
    CHECK(ranges(h.file) == std::vector<int64_t>{static_cast<int64_t>(tag.size()), static_cast<int64_t>(audio.size())});
    const int reads_after_first = s.reads.load();
    CHECK(reads_after_first > reads_after_open);   // the walk read the file again
    CHECK(ranges(h.file) == std::vector<int64_t>{static_cast<int64_t>(tag.size()), static_cast<int64_t>(audio.size())});
    CHECK(s.reads.load() == reads_after_first);    // kept: no second walk

    // frames of different bit rates without a header are walked at the analysis: the ranges are exact at once, no read
    const mb::Bytes vbr = mb::vbr({128, 160, 96, 192, 112, 128, 160, 96, 192, 112}, mb::FrameSpec{});
    MemoryStream vs;
    vs.data = vbr;
    const ag4_io vio = memory_io(vs, "mp3");
    const ag4_call_options vo = options_for(vio);
    Handle vh;
    REQUIRE(ag4_open(nullptr, &vo, &vh.file, nullptr) == AG4_OK);
    const int before = vs.reads.load();
    CHECK(ranges(vh.file) == std::vector<int64_t>{0, static_cast<int64_t>(vbr.size())});
    CHECK(vs.reads.load() == before);
}

TEST_CASE("ag4_get_audio_ranges: the arguments, the size query and a file that changed") {
    MemoryStream s;
    s.data = cbr_audio();
    const ag4_io io = memory_io(s, "mp3");
    const ag4_call_options o = options_for(io);
    Handle h;
    REQUIRE(ag4_open(nullptr, &o, &h.file, nullptr) == AG4_OK);
    int32_t count = -1;
    int64_t pairs[2] = {7, 7};
    CHECK(ag4_get_audio_ranges(h.file, nullptr, pairs, 0, &count, nullptr) == AG4_BUFFER_TOO_SMALL);
    CHECK(count == 1);
    CHECK(pairs[0] == 7);
    CHECK(ag4_get_audio_ranges(h.file, nullptr, pairs, -1, &count, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_get_audio_ranges(h.file, nullptr, pairs, 1, nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    ag4_call_options small{};
    small.struct_size = 4;
    CHECK(ag4_get_audio_ranges(h.file, &small, pairs, 1, &count, nullptr) == AG4_INVALID_ARGUMENT);

    MemoryStream changed;
    changed.data = cbr_audio();
    const ag4_io cio = memory_io(changed, "mp3");
    const ag4_call_options co = options_for(cio);
    Handle c;
    REQUIRE(ag4_open(nullptr, &co, &c.file, nullptr) == AG4_OK);
    changed.data.push_back(std::byte{0});
    CHECK(ag4_get_audio_ranges(c.file, nullptr, pairs, 1, &count, nullptr) == AG4_FILE_CHANGED);
    int32_t state = 0;
    CHECK(ag4_get_state(c.file, &state) == AG4_OK);
    CHECK(state == AG4_STATE_INVALID);
}

namespace {

// Custom I/O whose reads wait while `hold` is set, so that a reading call stays inside the library.
struct HoldingStream {
    MemoryStream inner;
    std::atomic<bool> hold{false};
    std::atomic<bool> waiting{false};
};

int32_t AG4_CALL holding_read(void* user, int64_t offset, uint8_t* buf, int32_t length) {
    auto* s = static_cast<HoldingStream*>(user);
    while (s->hold.load()) {
        s->waiting = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return memory_read(&s->inner, offset, buf, length);
}

ag4_status AG4_CALL holding_size(void* user, int64_t* out) { return memory_size(&static_cast<HoldingStream*>(user)->inner, out); }

}  // namespace

TEST_CASE("ag4_close while a reading call runs on the handle is Busy, the handle stays valid") {
    HoldingStream s;
    s.inner.data = cbr_audio();
    ag4_io io{};
    io.struct_size = sizeof io;
    io.user = &s;
    io.size = &holding_size;
    io.read_at = &holding_read;
    const ag4_call_options o = options_for(io);
    ag4_file* file = nullptr;
    REQUIRE(ag4_open(nullptr, &o, &file, nullptr) == AG4_OK);
    s.hold = true;
    ag4_status reader_status = AG4_OK;
    std::thread reader([&] {
        int32_t count = 0;
        reader_status = ag4_get_audio_ranges(file, nullptr, nullptr, 0, &count, nullptr);
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!s.waiting.load() && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (!s.waiting.load()) {   // the reader never reached the source: release it and fail instead of waiting for ever
        s.hold = false;
        reader.join();
        FAIL("the reading call did not read the source");
    }
    CHECK(ag4_close(file) == AG4_BUSY);
    s.hold = false;
    reader.join();
    CHECK(reader_status == AG4_OK);
    CHECK(ag4_close(file) == AG4_OK);
}
