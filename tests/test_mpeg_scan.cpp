// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/mpeg_scan.hpp"
#include "io/source.hpp"
#include "support/mpeg_builder.hpp"

#include <cstdint>
#include <vector>

using namespace ag4;
using namespace ag4::mpeg;
using namespace testsupport::mpegb;

namespace {

constexpr unsigned kLen = 417;  // a 128 kbit/s, 44.1 kHz frame without padding

FrameSpec spec128() { return FrameSpec{}; }

std::optional<Run> first_run(const Bytes& data, uint64_t from = 0, uint64_t limit = UINT64_MAX, uint32_t min_frames = 3, const Limits& l = Limits::defaults()) {
    MemorySource src(data);
    Budget budget(l);
    return find_first_run(src, from, limit, budget, min_frames);
}

}  // namespace

TEST_CASE("find_first_run: a clean file and a file of exactly three frames") {
    const Bytes ten = cbr(10, spec128());
    const auto r = first_run(ten);
    REQUIRE(r.has_value());
    CHECK(r->start == 0);
    CHECK(r->frames >= 3);
    CHECK(r->first.bitrate == 128000);
    CHECK_FALSE(r->open_end);

    const Bytes three = cbr(3, spec128());
    const auto t = first_run(three);
    REQUIRE(t.has_value());
    CHECK(t->frames == 3);
    CHECK(t->end == three.size());
}

TEST_CASE("find_first_run: two frames are not a run") {
    CHECK_FALSE(first_run(cbr(2, spec128())).has_value());
    CHECK_FALSE(first_run(cat({cbr(2, spec128()), junk(2000)})).has_value());
    // with min_frames = 2 they are
    CHECK(first_run(cbr(2, spec128()), 0, UINT64_MAX, 2).has_value());
}

TEST_CASE("find_first_run: junk in front, also junk that looks like frame headers") {
    const Bytes audio = cbr(10, spec128());
    const auto a = first_run(cat({junk(1000), audio}));
    REQUIRE(a.has_value());
    CHECK(a->start == 1000);

    // the inside of a JPEG: many FF Fx pairs that are not followed by a frame at the calculated distance
    const Bytes noisy = junk_with_syncs(20000, 3);
    const auto b = first_run(cat({noisy, audio}));
    REQUIRE(b.has_value());
    CHECK(b->start == 20000);
    CHECK_FALSE(first_run(noisy).has_value());
}

TEST_CASE("find_first_run: a run that ends at the end of the file, with the last frame cut") {
    Bytes data = cbr(3, spec128());
    data.resize(data.size() - 100);  // the third frame is cut
    const auto r = first_run(data);
    REQUIRE(r.has_value());
    CHECK(r->frames == 3);
    CHECK(r->open_end);
    CHECK(r->end == data.size());
}

TEST_CASE("find_first_run: stops at the limit; frames of a run may lie behind it") {
    const Bytes data = cat({junk(5000), cbr(10, spec128())});
    CHECK_FALSE(first_run(data, 0, 4000).has_value());
    const auto r = first_run(data, 0, 5001);  // the first frame starts at 5000, inside the limit; its followers lie behind it
    REQUIRE(r.has_value());
    CHECK(r->start == 5000);
    const auto from = first_run(data, 5001, UINT64_MAX);  // starting behind the first frame: finds the second one
    REQUIRE(from.has_value());
    CHECK(from->start == 5000 + kLen);
}

TEST_CASE("find_first_run: a frame of another sample rate in the middle does not extend the run") {
    FrameSpec other = spec128();
    other.sample_rate = 48000;
    // two frames of 44.1 kHz, one of 48 kHz, then 44.1 kHz again: no run of three of one stream until the last ones
    const Bytes data = cat({cbr(2, spec128()), frame(other), cbr(5, spec128())});
    const auto r = first_run(data);
    REQUIRE(r.has_value());
    CHECK(r->start == cbr(2, spec128()).size() + frame(other).size());   // the first two frames are 417 and 418 bytes long
}

TEST_CASE("find_first_run: the work budget counts the bytes examined one by one") {
    const Bytes noise = junk_with_syncs(2 * 1024 * 1024, 5);
    MemorySource src(noise);
    {
        Budget budget(Limits::defaults());  // 1 MiB without a structure
        try {
            (void)find_first_run(src, 0, UINT64_MAX, budget);
            FAIL("expected WorkBudgetExceeded");
        } catch (const Failure& f) {
            CHECK(f.status() == AG4_WORK_BUDGET_EXCEEDED);
        }
    }
    {
        Limits l;
        l.max_scan_without_structure = 4 * Limits::kMiB;
        l.max_scan_bytes_per_analysis = 4 * Limits::kMiB;
        Budget budget(l);
        CHECK_FALSE(find_first_run(src, 0, UINT64_MAX, budget).has_value());
        CHECK(budget.unstructured.used() == noise.size());   // every position was examined once
        CHECK(budget.scan_bytes.used() == noise.size());
    }
    {   // two gaps of 600 KiB each, a run in between: the counter without a structure starts again at the run
        Limits l = Limits::defaults();
        const Bytes data = cat({junk(600 * 1024), cbr(10, spec128())});
        MemorySource s(data);
        Budget budget(l);
        const auto r = find_first_run(s, 0, UINT64_MAX, budget);
        REQUIRE(r.has_value());
        CHECK(budget.unstructured.used() == 0);
        CHECK(budget.scan_bytes.used() == 600 * 1024);
    }
}

TEST_CASE("walk_frames: 100 constant bit rate frames") {
    const Bytes data = cbr(100, spec128());
    MemorySource src(data);
    Budget budget(Limits::defaults());
    const auto run = find_first_run(src, 0, UINT64_MAX, budget);
    REQUIRE(run.has_value());
    const WalkResult w = walk_frames(src, *run, data.size(), budget, false);
    CHECK(w.first_frame == 0);
    CHECK(w.frames == 100);
    CHECK(w.end == data.size());
    CHECK(w.lost_bytes == 0);
    CHECK(w.cut_bytes == 0);
    CHECK(w.bitrate_sum == 100 * 128);
    CHECK_FALSE(w.bitrates_differ);
}

TEST_CASE("walk_frames: junk behind the last frame is not part of the audio") {
    const Bytes audio = cbr(100, spec128());
    const Bytes data = cat({audio, junk(1000)});
    MemorySource src(data);
    Budget budget(Limits::defaults());
    const auto run = find_first_run(src, 0, UINT64_MAX, budget);
    REQUIRE(run.has_value());
    const WalkResult w = walk_frames(src, *run, data.size(), budget, false);
    CHECK(w.frames == 100);
    CHECK(w.end == audio.size());
    CHECK(w.lost_bytes == 1000);
}

TEST_CASE("walk_frames: a frame with a damaged header between two valid frames is skipped") {
    Bytes data = cbr(100, spec128());
    // frame number 50 starts behind the 50 frames before it (the builder's own padding rule gives their lengths)
    size_t pos = cbr(50, spec128()).size();
    data[pos] = std::byte{0xFE};  // the sync byte is damaged
    MemorySource src(data);
    Budget budget(Limits::defaults());
    const auto run = find_first_run(src, 0, UINT64_MAX, budget);
    REQUIRE(run.has_value());
    const WalkResult w = walk_frames(src, *run, data.size(), budget, false);
    CHECK(w.frames == 99);      // the damaged frame is not counted ...
    CHECK(w.end == data.size());    // ... but the frames behind it are
    CHECK(w.lost_bytes == 0);   // and it was skipped as a whole, not byte by byte
}

TEST_CASE("walk_frames: a variable bit rate file") {
    const Bytes data = vbr({128, 160, 96, 192, 128, 64, 256, 128, 128, 320, 32, 128}, spec128());
    MemorySource src(data);
    Budget budget(Limits::defaults());
    const auto run = find_first_run(src, 0, UINT64_MAX, budget);
    REQUIRE(run.has_value());
    const WalkResult w = walk_frames(src, *run, data.size(), budget, false);
    CHECK(w.frames == 12);
    CHECK(w.bitrates_differ);
    CHECK(w.bitrate_sum == 128 + 160 + 96 + 192 + 128 + 64 + 256 + 128 + 128 + 320 + 32 + 128);
}

TEST_CASE("walk_frames: the first frame can be a header frame that is not counted") {
    FrameSpec header = spec128();
    header.kbps = 64;   // a Xing frame often has another bit rate than the audio
    const Bytes data = cat({frame(header), cbr(50, spec128())});
    MemorySource src(data);
    Budget budget(Limits::defaults());
    const auto run = find_first_run(src, 0, UINT64_MAX, budget);
    REQUIRE(run.has_value());
    const WalkResult counted = walk_frames(src, *run, data.size(), budget, false);
    const WalkResult not_counted = walk_frames(src, *run, data.size(), budget, true);
    CHECK(counted.frames == 51);
    CHECK(not_counted.frames == 50);
    CHECK(not_counted.bitrate_sum == 50 * 128);
    CHECK_FALSE(not_counted.bitrates_differ);   // the bit rate of the header frame does not count
    CHECK(counted.end == not_counted.end);
}

TEST_CASE("walk_frames: a cut last frame is not part of the audio") {
    Bytes data = cbr(20, spec128());
    const uint64_t whole = data.size();
    data.resize(data.size() - 200);   // the last frame loses 200 bytes
    MemorySource src(data);
    Budget budget(Limits::defaults());
    const auto run = find_first_run(src, 0, UINT64_MAX, budget);
    REQUIRE(run.has_value());
    const WalkResult w = walk_frames(src, *run, data.size(), budget, false);
    CHECK(w.frames == 19);
    CHECK(w.end + w.cut_bytes == data.size());
    CHECK(w.end < whole - 200);
}

TEST_CASE("walk_frames: a frame header that straddles the 64 KiB block boundary") {
    // enough frames to cross several blocks; every position of the boundary region is exercised by shifting the start with junk
    for (size_t shift : {0u, 1u, 2u, 3u, 4u, 5u, 77u}) {
        const Bytes data = cat({junk(shift), cbr(400, spec128())});   // 400 frames = about 167 KB
        MemorySource src(data);
        Budget budget(Limits::defaults());
        const auto run = find_first_run(src, 0, UINT64_MAX, budget);
        REQUIRE(run.has_value());
        const WalkResult w = walk_frames(src, *run, data.size(), budget, false);
        INFO("shift " << shift);
        CHECK(w.frames == 400);
        CHECK(w.lost_bytes == 0);
        CHECK(w.end == data.size());
    }
}

TEST_CASE("walk_frames: the number of read calls is about one per 64 KiB") {
    const Bytes data = cbr(12000, spec128());   // about 5 MB
    MemorySource mem(data);
    CountingSource counting(mem);
    Budget budget(Limits::defaults());
    const auto run = find_first_run(counting, 0, UINT64_MAX, budget);
    REQUIRE(run.has_value());
    const uint64_t before = counting.calls();
    const WalkResult w = walk_frames(counting, *run, data.size(), budget, false);
    CHECK(w.frames == 12000);
    CHECK(counting.calls() - before <= data.size() / (64 * 1024) + 2);
}

TEST_CASE("last_run: finds the last run in a window, not a run of two frames") {
    const Bytes data = cat({cbr(50, spec128()), junk(3000), cbr(10, spec128()), junk(500)});
    MemorySource src(data);
    Budget budget(Limits::defaults());
    const auto first = find_first_run(src, 0, UINT64_MAX, budget);
    REQUIRE(first.has_value());
    const auto r = last_run(src, first->first, 0, data.size());
    REQUIRE(r.has_value());
    const uint64_t second_start = cbr(50, spec128()).size() + 3000;
    CHECK(r->start == second_start);
    CHECK(r->frames == 10);
    CHECK(r->end == second_start + cbr(10, spec128()).size());
    CHECK_FALSE(r->open_end);

    // a window with two frames only
    const Bytes tail = cat({junk(2000), cbr(2, spec128()), junk(300)});
    MemorySource tail_src(tail);
    CHECK_FALSE(last_run(tail_src, first->first, 0, tail.size()).has_value());
}

TEST_CASE("last_run: a run that reaches the end of the window is open") {
    const Bytes data = cat({junk(2000), cbr(10, spec128())});
    MemorySource src(data);
    Budget budget(Limits::defaults());
    const auto first = find_first_run(src, 0, UINT64_MAX, budget);
    REQUIRE(first.has_value());
    const auto r = last_run(src, first->first, 0, data.size() - 100);   // the window ends inside the last frame
    REQUIRE(r.has_value());
    CHECK(r->open_end);
    CHECK(r->end == data.size() - 100);
}
