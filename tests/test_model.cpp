// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "model/model.hpp"

#include <cstdint>
#include <limits>

using namespace ag4;

TEST_CASE("Diagnostics: keeps the first entries, counts the rest, and the cap is deterministic") {
    Diagnostics d;
    for (size_t i = 0; i < Diagnostics::kMaxEntries; ++i) d.add(Severity::Warning, i, "file", "entry " + std::to_string(i));
    REQUIRE(d.entries().size() == Diagnostics::kMaxEntries);
    CHECK(d.dropped() == 0);
    CHECK(d.entries().back().text == "entry 999");  // the last one that fits is the 1000th

    d.add(Severity::Warning, 5000, "file", "one too many");
    d.add(Severity::Info, 5001, "file", "and another");
    CHECK(d.entries().size() == Diagnostics::kMaxEntries);
    CHECK(d.dropped() == 2);
    CHECK(d.entries().front().text == "entry 0");
    CHECK(d.entries().back().text == "entry 999");
}

TEST_CASE("Diagnostics: an entry keeps its position, path, severity and text") {
    Diagnostics d;
    d.add(Severity::Info, 4096, "id3v2/TIT2", "text");
    REQUIRE(d.entries().size() == 1);
    CHECK(d.entries()[0].severity == Severity::Info);
    CHECK(d.entries()[0].position == 4096);
    CHECK(d.entries()[0].structure_path == "id3v2/TIT2");
    CHECK(d.entries()[0].text == "text");
}

TEST_CASE("ranges_valid: sorted, disjoint, non-empty and inside the file") {
    AudioRanges r;
    r.ranges = {{10, 5}, {20, 5}};
    CHECK(ranges_valid(r, 100));
    r.ranges = {{10, 5}, {15, 5}};  // adjacent ranges are valid
    CHECK(ranges_valid(r, 100));
    r.ranges = {};
    CHECK(ranges_valid(r, 100));  // no range at all is a valid (empty) answer

    r.ranges = {{10, 10}, {15, 5}};  // overlap
    CHECK_FALSE(ranges_valid(r, 100));
    r.ranges = {{10, 0}};  // empty range
    CHECK_FALSE(ranges_valid(r, 100));
    r.ranges = {{90, 20}};  // past the end of the file
    CHECK_FALSE(ranges_valid(r, 100));
    r.ranges = {{20, 5}, {10, 5}};  // not sorted
    CHECK_FALSE(ranges_valid(r, 100));
    r.ranges = {{std::numeric_limits<uint64_t>::max() - 1, 5}};  // offset + length overflows
    CHECK_FALSE(ranges_valid(r, std::numeric_limits<uint64_t>::max()));
    r.ranges = {{0, 100}};  // exactly the file
    CHECK(ranges_valid(r, 100));
}

TEST_CASE("layout_is_consistent: children lie inside their parent, in order, without overlap") {
    LayoutNode root{"file", {0, 100}, Understanding::Understood, {}};
    root.children = {{"a", {0, 10}, Understanding::Opaque, {}}, {"b", {10, 80}, Understanding::Understood, {}}, {"c", {90, 10}, Understanding::Opaque, {}}};
    CHECK(layout_is_consistent(root, 100));

    LayoutNode too_long = root;
    too_long.children[2].range = {90, 20};  // ends behind its parent
    CHECK_FALSE(layout_is_consistent(too_long, 100));

    LayoutNode overlapping = root;
    overlapping.children[1].range = {5, 85};
    CHECK_FALSE(layout_is_consistent(overlapping, 100));

    LayoutNode overlap_by_one = root;
    overlap_by_one.children[1].range = {9, 81};  // starts one byte inside the first child
    CHECK_FALSE(layout_is_consistent(overlap_by_one, 100));

    LayoutNode touching = root;
    touching.children[1].range = {10, 80};  // starts exactly where the first child ends: fine
    CHECK(layout_is_consistent(touching, 100));

    LayoutNode outside = root;
    outside.range = {0, 200};  // the root is larger than the file
    CHECK_FALSE(layout_is_consistent(outside, 100));

    LayoutNode nested = root;
    nested.children[1].children = {{"x", {10, 20}, Understanding::Understood, {}}, {"y", {30, 20}, Understanding::Damaged, {}}};
    CHECK(layout_is_consistent(nested, 100));
    nested.children[1].children[1].range = {30, 70};  // leaves its parent
    CHECK_FALSE(layout_is_consistent(nested, 100));
}

TEST_CASE("layout_covered_bytes: the sum of the leaves") {
    LayoutNode root{"file", {0, 100}, Understanding::Understood, {}};
    root.children = {{"a", {0, 10}, Understanding::Opaque, {}}, {"b", {10, 90}, Understanding::Understood, {}}};
    CHECK(layout_covered_bytes(root) == 100);
    root.children[1].range = {10, 60};  // a gap of 30 bytes
    CHECK(layout_covered_bytes(root) == 70);
    CHECK(layout_covered_bytes(LayoutNode{"file", {0, 5}, Understanding::Understood, {}}) == 5);  // a leaf is itself
}

TEST_CASE("duration_ms: exact integer arithmetic") {
    AudioProperties p;
    p.sample_rate = 44100;
    p.samples = 44100ull * 3 + 441;
    CHECK(duration_ms(p) == 3010);
    p.samples = 44099;  // rounds down
    CHECK(duration_ms(p) == 999);
    p.sample_rate = 0;
    CHECK(duration_ms(p) == 0);
    p.sample_rate = 1;
    p.samples = std::numeric_limits<uint64_t>::max();  // the product with 1000 does not fit
    CHECK(duration_ms(p) == std::numeric_limits<uint64_t>::max());
}

TEST_CASE("FileModel: a default model is empty and valid") {
    FileModel m;
    CHECK(m.format.container == Container::Unknown);
    CHECK(m.audio.samples == 0);
    CHECK_FALSE(m.audio_ranges.exact);
    CHECK(m.audio_ranges.ranges.empty());
    CHECK(m.diagnostics.entries().empty());
}
