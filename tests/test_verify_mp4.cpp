// SPDX-License-Identifier: LGPL-2.1-or-later
// Step 8a, Task 3: the independent check of the positions of an MP4 plan, and the executor on MP4 files.  The plans are made by hand here, from small files of
// the reference (tests/data/mp4_write/vectors.txt); every fault is planted in a right plan and must be found.
#include "catch2/catch_amalgamated.hpp"

#include "formats/mp4_reader.hpp"
#include "session/analyze.hpp"
#include "session/call_context.hpp"
#include "support/executor_fixture.hpp"
#include "support/mp4_vectors.hpp"
#include "write/verify_mp4.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <vector>

using namespace ag4;
using namespace writecheck;

namespace {

const Path kMp4File = "/d/song.m4a";

const Bytes& input(const std::string& name) { return testsupport::mp4v::vectors().inputs.at(name); }

uint32_t get32(const Bytes& b, size_t at) {
    uint32_t v = 0;
    for (size_t i = 0; i < 4; ++i) v = v << 8 | static_cast<uint8_t>(b.at(at + i));
    return v;
}
void put32(Bytes& b, size_t at, uint32_t v) {
    for (size_t i = 0; i < 4; ++i) b.at(at + i) = static_cast<std::byte>(v >> (24 - 8 * i) & 0xFF);
}
uint32_t fourcc(const char* s) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v = v << 8 | static_cast<unsigned char>(s[i]);
    return v;
}
// The start of the `n`th box of the type `type` (its size field), found by the four letters.
size_t box_at(const Bytes& b, const char* type, size_t n = 0) {
    for (size_t i = 4; i + 4 <= b.size(); ++i)
        if (get32(b, i) == fourcc(type) && n-- == 0) return i - 4;
    throw std::runtime_error(std::string("no box ") + type);
}
Bytes part(const Bytes& b, size_t at, size_t n) { return Bytes(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(at + n)); }
Bytes box(const char* type, const Bytes& payload) {
    Bytes b(8);
    put32(b, 0, static_cast<uint32_t>(8 + payload.size()));
    put32(b, 4, fourcc(type));
    b.insert(b.end(), payload.begin(), payload.end());
    return b;
}

// A plan as a list of replacements of the original, by offset.
struct Patchwork {
    struct Change {
        size_t length;
        Bytes bytes;
    };
    std::map<size_t, Change> changes;
    void at(size_t offset, size_t length, Bytes bytes) { changes[offset] = {length, std::move(bytes)}; }

    WritePlan plan(const Bytes& b, PlanMode mode = PlanMode::Rebuild) const {
        WritePlan p;
        p.old_size = b.size();
        p.mode = mode;
        uint64_t cursor = 0;
        for (const auto& [offset, c] : changes) {
            if (offset > cursor) p.steps.push_back(copy_step({cursor, offset - cursor}, RangeKind::Opaque));
            p.steps.push_back(emit_step({offset, c.length}, RangeKind::ContainerMeta, c.bytes));
            cursor = offset + c.length;
        }
        if (cursor < b.size()) p.steps.push_back(copy_step({cursor, b.size() - cursor}, RangeKind::Opaque));
        return p;
    }
};

// A box with `by` added to `count` numbers of 4 bytes at `first`.
void shift(Patchwork& w, const Bytes& b, size_t box, size_t first, size_t count, uint32_t by) {
    Bytes x = part(b, box, get32(b, box));
    for (size_t i = 0; i < count; ++i) put32(x, first + 4 * i, get32(x, first + 4 * i) + by);
    w.at(box, x.size(), x);
}
void shift_stco(Patchwork& w, const Bytes& b, size_t n, uint32_t by) {
    const size_t at = box_at(b, "stco", n);
    shift(w, b, at, 16, get32(b, at + 12), by);
}

// The right plan: 40 bytes of `free` in front of the first mdat, every position 40 higher.
Patchwork insertion(const Bytes& b, size_t stcos, uint32_t by = 40) {
    Patchwork w;
    w.at(box_at(b, "mdat"), 0, box("free", Bytes(by - 8)));
    for (size_t i = 0; i < stcos; ++i) shift_stco(w, b, i, by);
    return w;
}

ag4_status check(const WritePlan& plan, const Bytes& b, std::string* message = nullptr) {
    const MemorySource src(b);
    return status_of([&] { verify_mp4_positions(plan, src, Limits()); }, message);
}
void expect_found(const WritePlan& plan, const Bytes& b, const std::string& word) {
    std::string message;
    CHECK(check(plan, b, &message) == AG4_INTERNAL);
    INFO("message: " << message);
    CHECK(message.find(word) != std::string::npos);
}
void expect_right(const WritePlan& plan, const Bytes& b) {
    std::string message;
    const ag4_status s = check(plan, b, &message);
    INFO(message);
    CHECK(s == AG4_OK);
}

// video_chapters: a video track (stco), a sound track (co64), a text track (stco), their chunks interleaved.
Patchwork three_tracks(const Bytes& b) {
    Patchwork w = insertion(b, 2);
    const size_t at = box_at(b, "co64");
    Bytes x = part(b, at, get32(b, at));
    for (size_t i = 0; i < get32(x, 12); ++i) put32(x, 20 + 8 * i, get32(x, 20 + 8 * i) + 40);
    w.at(at, x.size(), x);
    return w;
}

}  // namespace

TEST_CASE("verify mp4: right plans pass", "[mp4-write][verify]") {
    for (const auto& [name, b] : testsupport::mp4v::vectors().inputs) {
        if (name.starts_with("damaged_ilst")) continue;
        INFO(name);
        WritePlan nothing;
        nothing.old_size = b.size();
        nothing.steps.push_back(copy_step({0, b.size()}, RangeKind::Opaque));
        expect_right(nothing, b);
    }
    expect_right(insertion(input("front_noroom"), 1).plan(input("front_noroom")), input("front_noroom"));
    expect_right(three_tracks(input("video_chapters")).plan(input("video_chapters")), input("video_chapters"));
}

TEST_CASE("verify mp4: a wrong, a forgotten and an exchanged table", "[mp4-write][verify]") {
    const Bytes b = input("video_chapters");
    const size_t first = box_at(b, "stco", 0), last = box_at(b, "stco", 1), wide = box_at(b, "co64");
    const Patchwork right = three_tracks(b);
    for (const size_t entry : {size_t{0}, size_t{2}}) {   // one entry off by one
        for (const int by : {-1, 1}) {
            Patchwork w = right;
            Bytes& x = w.changes[last].bytes;
            put32(x, 16 + 4 * entry, get32(x, 16 + 4 * entry) + static_cast<uint32_t>(by));
            expect_found(w.plan(b), b, "entry " + std::to_string(entry + 1));
        }
    }
    for (const size_t table : {first, last, wide}) {   // the table of one track left as it was: that track would play garbage, the others would not
        Patchwork w = right;
        w.changes.erase(table);
        expect_found(w.plan(b), b, "its target stands at");
    }
    Patchwork swapped = right;   // two tracks exchanged
    std::swap(swapped.changes[first].bytes, swapped.changes[last].bytes);
    expect_found(swapped.plan(b), b, "its target stands at");
    Patchwork ids = right;       // the IDs of two tracks exchanged
    const size_t one = box_at(b, "tkhd", 0), two = box_at(b, "tkhd", 1);
    ids.at(one, get32(b, one), part(b, two, get32(b, two)));
    ids.at(two, get32(b, two), part(b, one, get32(b, one)));
    expect_found(ids.plan(b), b, "tracks or their order");
    Patchwork renamed = right;   // a table that is gone
    put32(renamed.changes[last].bytes, 4, fourcc("free"));
    expect_found(renamed.plan(b), b, "tables of positions");
}

TEST_CASE("verify mp4: a table widened to co64, right and with one entry cut", "[mp4-write][verify]") {
    const Bytes b = input("front_noroom");
    const size_t at = box_at(b, "stco");
    const uint32_t count = get32(b, at + 12), growth = 4 * count;
    const auto widened = [&](uint32_t entries, uint32_t parents) {
        Bytes x(8);
        put32(x, 4, entries);
        for (uint32_t i = 0; i < entries; ++i) {
            Bytes e(8);
            put32(e, 4, get32(b, at + 16 + 4 * i) + growth);
            x.insert(x.end(), e.begin(), e.end());
        }
        x.resize(8 + 8 * count);   // the box keeps its size when an entry is cut
        Patchwork w;
        w.at(at, 16 + 4 * count, box("co64", x));
        for (const char* parent : {"moov", "trak", "mdia", "minf", "stbl"}) {
            Bytes size(4);
            put32(size, 0, get32(b, box_at(b, parent)) + parents);
            w.at(box_at(b, parent), 4, size);
        }
        return w.plan(b);
    };
    expect_right(widened(count, growth), b);
    expect_found(widened(count - 1, growth), b, "numbers of entries differ");
    expect_found(widened(count, growth - 8), b, "boxes");
}

TEST_CASE("verify mp4: a moov 8 bytes too small, an mdat not copied whole", "[mp4-write][verify]") {
    const Bytes b = input("front_noroom");
    Patchwork small = insertion(b, 1);
    Bytes size(4);
    put32(size, 0, get32(b, box_at(b, "moov")) - 8);
    small.at(box_at(b, "moov"), 4, size);
    expect_found(small.plan(b), b, "boxes");
    const size_t mdat = box_at(b, "mdat");
    Patchwork cut = insertion(b, 1);
    cut.at(mdat + 20, 1, part(b, mdat + 20, 1));   // the same byte, but written and not copied
    expect_found(cut.plan(b), b, "is not copied whole");
    Patchwork grown = insertion(b, 1);   // 40 bytes that are no box
    grown.changes[mdat].bytes = Bytes(40);
    expect_found(grown.plan(b), b, "boxes");
}

TEST_CASE("verify mp4: saio and iloc", "[mp4-write][verify]") {
    {
        const Bytes b = input("saio_v0");
        const size_t at = box_at(b, "saio");
        Patchwork w = insertion(b, 1);
        expect_found(w.plan(b), b, "saio");   // left as it was
        shift(w, b, at, 16, get32(b, at + 12), 40);
        expect_right(w.plan(b), b);
    }
    {   // version 0, base width 0, offset width 4: one item, two extents of 8 bytes, the first offset at 8 + 4 + 2 + 2 + 2 + 2 + 2
        const Bytes b = input("iloc_v0");
        const size_t at = box_at(b, "iloc");
        Patchwork w = insertion(b, 1);
        expect_found(w.plan(b), b, "iloc");
        Bytes x = part(b, at, get32(b, at));
        for (const size_t p : {size_t{22}, size_t{30}}) put32(x, p, get32(x, p) + 40);
        w.at(at, x.size(), x);
        expect_right(w.plan(b), b);
        put32(x, 30, get32(x, 30) - 40);
        w.at(at, x.size(), x);
        expect_found(w.plan(b), b, "entry 2");
    }
}

TEST_CASE("verify mp4: entries into another file keep their value, a target that is not copied is found", "[mp4-write][verify]") {
    {
        const Bytes b = input("external_track");
        expect_right(insertion(b, 1).plan(b), b);
        expect_found(insertion(b, 2).plan(b), b, "table 1");   // the external table moved too
    }
    {
        const Bytes b = input("stale_into_free");
        const size_t at = box_at(b, "free");
        Patchwork same;   // in place too: the bytes the entry names would be gone
        same.at(at, get32(b, at), box("free", Bytes(get32(b, at) - 8)));
        expect_found(same.plan(b, PlanMode::InPlace), b, "which the plan does not copy");
        Patchwork moved = insertion(b, 1);
        moved.at(at, get32(b, at), box("free", Bytes(get32(b, at) - 8)));
        expect_found(moved.plan(b), b, "which the plan does not copy");
    }
    expect_right(insertion(input("fragmented"), 1).plan(input("fragmented")), input("fragmented"));   // its fragment names nothing; more in test_mp4_fragment_save.cpp
    {   // a reference without the flag that names no file is this file; the tables in a `meco` count
        expect_right(insertion(input("unnamed_reference"), 2).plan(input("unnamed_reference")), input("unnamed_reference"));
        expect_found(insertion(input("unnamed_reference"), 1).plan(input("unnamed_reference")), input("unnamed_reference"), "table 1");
        expect_found(insertion(input("meco"), 1).plan(input("meco")), input("meco"), "meco");
    }
}

// ---- the executor

namespace {

struct Saved {
    ag4_status status = AG4_OK;
    std::string message;
    SaveReport report;
    FileModel old_model, model;
    AudioRanges exact;
    Bytes now;
};

Saved save(const Bytes& b, const WritePlan& plan, const ConfigValues& config = ConfigValues()) {
    Saved r;
    const MemorySource src(b);
    r.old_model = read_model(src, ".m4a", config, false);
    r.exact = ranges_to_protect(src, r.old_model, config.limits());
    execfix::Sim sim(kMp4File, b);
    const Identity recorded = execfix::identity_in(sim.fs, kMp4File);
    CallContext context(nullptr);
    Identity identity;
    r.status = status_of(
        [&] { r.report = execute_save(sim.fs, kMp4File, recorded, r.old_model, r.exact, plan, config, context, r.model, identity, execfix::fixed()); }, &r.message);
    r.now = sim.fs.contents(kMp4File);
    CHECK(sim.names() == std::vector<std::string>{"song.m4a"});
    return r;
}

// Every box type `from` that is a handler or the like becomes `to`.
Bytes with(Bytes b, const char* from, const char* to) {
    for (size_t i = 0; i + 4 <= b.size(); ++i)
        if (get32(b, i) == fourcc(from)) put32(b, i, fourcc(to));
    return b;
}

ConfigValues verify_structure() {
    ConfigValues c;
    c.assign_int(AG4_OPT_VERIFY, static_cast<int64_t>(VerifyLevel::Structure));
    c.validate();
    return c;
}

}  // namespace

TEST_CASE("executor: two sound tracks whose samples interleave, in both levels of the check", "[mp4-write][verify][executor]") {
    const Bytes b = with(input("video_chapters"), "vide", "soun");
    const WritePlan plan = three_tracks(b).plan(b);
    for (const ConfigValues& config : {ConfigValues(), verify_structure()}) {
        const Saved r = save(b, plan, config);
        INFO(r.message);
        REQUIRE(r.status == AG4_OK);
        CHECK_FALSE(std::is_sorted(r.exact.ranges.begin(), r.exact.ranges.end(), [](const ByteRange& x, const ByteRange& y) { return x.offset < y.offset; }));
        CHECK(r.now == apply_plan(plan, b));
        const MemorySource now(r.now);
        const AudioRanges after = compute_exact_audio_ranges(now, r.model, Limits());
        CHECK(execfix::bytes_of(r.now, after.ranges) == execfix::bytes_of(b, r.exact.ranges));
    }
}

TEST_CASE("executor: a wrong position is found before anything is written", "[mp4-write][verify][executor]") {
    const Bytes b = input("video_chapters");
    Patchwork w = three_tracks(b);
    w.changes.erase(box_at(b, "stco", 0));   // the video track: the digest of the sound would not notice
    const Saved r = save(b, w.plan(b));
    CHECK(r.status == AG4_INTERNAL);
    CHECK(r.message.find("MP4 plan verifier") != std::string::npos);
    CHECK(r.now == b);
}

TEST_CASE("executor: a video without sound is written, its media data are checked", "[mp4-write][verify][executor]") {
    const Bytes b = with(input("front_noroom"), "soun", "vide");
    const WritePlan plan = insertion(b, 1).plan(b);
    for (const ConfigValues& config : {ConfigValues(), verify_structure()}) {
        const Saved r = save(b, plan, config);
        INFO(r.message);
        REQUIRE(r.status == AG4_OK);
        CHECK(r.old_model.audio_ranges.ranges.empty());
        REQUIRE(r.exact.ranges.size() == 1);
        CHECK(r.exact.ranges[0].offset == box_at(b, "mdat") + 8);
        CHECK(r.exact.ranges[0].length == 40 + 56 + 24);
        CHECK(r.now == apply_plan(plan, b));
    }
}

TEST_CASE("executor: iTunSMPB may change the encoder delay only when the plan says so", "[mp4-write][verify][executor]") {
    const Bytes b = input("smpb");
    size_t at = 0;   // the item that holds iTunSMPB
    for (size_t n = 0;; ++n) {
        at = box_at(b, "----", n);
        const Bytes item = part(b, at, get32(b, at));
        const std::string text(reinterpret_cast<const char*>(item.data()), item.size());
        if (text.find("iTunSMPB") != std::string::npos) break;
    }
    Patchwork w;
    w.at(at, get32(b, at), box("free", Bytes(get32(b, at) - 8)));
    WritePlan plan = w.plan(b, PlanMode::InPlace);
    const Saved refused = save(b, plan);
    CHECK(refused.old_model.audio.encoder_delay == 0x840);
    CHECK(refused.status == AG4_VERIFICATION_FAILED);
    CHECK(refused.message.find("encoder delay") != std::string::npos);
    CHECK(refused.now == b);   // written back
    plan.gapless_changed = true;
    const Saved done = save(b, plan);
    INFO(done.message);
    CHECK(done.status == AG4_OK);
    CHECK(done.model.audio.encoder_delay == 0);
}
