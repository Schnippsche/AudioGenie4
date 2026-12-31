// SPDX-License-Identifier: LGPL-2.1-or-later
// Step 9, Task 2: the pages of an Ogg file whose comment changes.  The expected files are those of the reference (tests/data/ogg_write/vectors.txt), by their
// SHA-256; every plan also passes the verifier of the pages, which shares no code with the layout.
#include "catch2/catch_amalgamated.hpp"

#include "formats/ogg_page.hpp"
#include "formats/ogg_reader.hpp"
#include "support/ogg_vectors.hpp"
#include "support/write_checks.hpp"
#include "write/ogg_layout.hpp"
#include "write/verify_ogg.hpp"
#include "write/verify_plan.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <vector>

using namespace ag4;
using namespace writecheck;
using namespace testsupport::oggv;

namespace {

Bytes payload_of(size_t title) {
    Bytes b;
    const auto text = [&](const std::string& s) {
        put_le32(b, static_cast<uint32_t>(s.size()));
        for (const char c : s) b.push_back(static_cast<std::byte>(c));
    };
    text("reference");
    put_le32(b, 1);
    text("TITLE=" + std::string(title, 'x'));
    return b;
}

ConfigValues config_of(int64_t room, WriteStrategy strategy = WriteStrategy::Auto) {
    ConfigValues c;
    c.assign_int(AG4_OPT_PADDING_OPUS_TAGS, room);
    c.assign_int(AG4_OPT_WRITE, static_cast<int64_t>(strategy));
    c.validate();
    return c;
}

struct Done {
    ag4_status status = AG4_OK;
    std::string message;
    WritePlan plan;
    FileModel model;
    bool in_place = false;
    Bytes file;
};

Done lay_out(const Bytes& b, size_t title, const ConfigValues& config) {
    Done d;
    const MemorySource src(b);
    d.plan.old_size = b.size();
    d.status = status_of([&] {
        d.model = read_ogg(src, ReaderOptions());
        OggSteps s = lay_out_ogg(src, d.model, payload_of(title), config);
        d.plan.steps = std::move(s.steps);
        d.in_place = s.in_place;
        if (s.in_place) d.plan.mode = PlanMode::InPlace;
    }, &d.message);
    if (d.status != AG4_OK) return d;
    std::string wrong;
    const ag4_status verdict = status_of([&] {
        verify_plan(d.plan, d.model, compute_ogg_audio_ranges(src, d.model, Limits()), Limits());
        verify_ogg_pages(d.plan, src, d.model, Limits());
    }, &wrong);
    INFO(wrong);
    CHECK(verdict == AG4_OK);
    d.file = apply_plan(d.plan, b);
    return d;
}

// The plan whose emitted bytes are those of `file`, which differs from the planned file only there.
WritePlan with_bytes(WritePlan plan, const Bytes& planned, const Bytes& file) {
    size_t at = 0;
    for (Step& s : plan.steps) {
        const size_t n = static_cast<size_t>(new_length(s));
        if (s.kind == StepKind::Emit) std::copy_n(file.begin() + static_cast<std::ptrdiff_t>(at), n, s.bytes.begin());
        else REQUIRE(std::equal(file.begin() + static_cast<std::ptrdiff_t>(at), file.begin() + static_cast<std::ptrdiff_t>(at + n), planned.begin() + static_cast<std::ptrdiff_t>(at)));
        at += n;
    }
    return plan;
}

}  // namespace

TEST_CASE("ogg layout: every case of the reference, byte for byte", "[ogg-write][layout]") {
    std::map<std::string, Bytes> results;
    size_t in_place = 0, rebuilt = 0, refused = 0;
    for (const Case& c : vectors().cases) {
        INFO(c.name);
        const Bytes& b = c.input[0] == '=' ? results.at(c.input.substr(1)) : vectors().inputs.at(c.input);
        Done d = lay_out(b, c.title, config_of(c.room));
        if (c.result.starts_with("AG4_")) {
            REQUIRE(c.result == "AG4_UNSUPPORTED");
            CHECK(d.status == AG4_UNSUPPORTED);
            ++refused;
            continue;
        }
        INFO(d.message);
        REQUIRE(d.status == AG4_OK);
        CHECK((d.in_place ? "in-place" : "rebuild") == c.result);
        if (d.in_place) CHECK(d.plan.in_place_capable());
        CHECK(d.file.size() == c.length);
        CHECK(sha(d.file) == c.sha256);
        (d.in_place ? in_place : rebuilt)++;
        results[c.name] = std::move(d.file);
    }
    CHECK(in_place == 42);
    CHECK(rebuilt == 101);
    CHECK(refused == 11);
}

TEST_CASE("ogg layout: the strategies", "[ogg-write][layout]") {
    const Bytes& b = vectors().inputs.at("vorbis");
    CHECK(lay_out(b, 2, config_of(0, WriteStrategy::InPlaceOnly)).in_place);
    const Done refused = lay_out(b, 500, config_of(0, WriteStrategy::InPlaceOnly));
    CHECK(refused.status == AG4_UNSUPPORTED);
    CHECK(refused.message.find("in place") != std::string::npos);
    const Done rebuilt = lay_out(b, 2, config_of(0, WriteStrategy::AlwaysRebuild));
    REQUIRE(rebuilt.status == AG4_OK);
    CHECK_FALSE(rebuilt.in_place);
    CHECK(rebuilt.file.size() < b.size());
}

TEST_CASE("ogg layout: a removal of more bytes than MaxPadding is a rebuild", "[ogg-write][layout]") {
    ConfigValues config;
    for (const int32_t other : {AG4_OPT_PADDING_ID3V2, AG4_OPT_PADDING_FLAC, AG4_OPT_PADDING_ASF, AG4_OPT_PADDING_MP4, AG4_OPT_PADDING_OPUS_TAGS, AG4_OPT_PADDING_RIFF}) config.assign_int(other, 0);
    config.assign_int(AG4_OPT_MAX_PADDING, 1000);
    config.validate();
    const Bytes& b = vectors().inputs.at("opus_long");
    const Done d = lay_out(b, 10, config);
    REQUIRE(d.status == AG4_OK);
    CHECK_FALSE(d.in_place);
    CHECK(d.file.size() < 3000);
}

TEST_CASE("ogg layout: the checksum of a renumbered page follows from the old one", "[ogg-write][layout]") {
    uint32_t x = 1;
    const auto draw = [&] { return x = x * 1664525u + 1013904223u; };
    for (int k = 0; k < 1000; ++k) {
        const size_t segments = k == 0 ? 255 : draw() >> 24;
        Bytes page;
        for (const char c : std::string("OggS")) page.push_back(static_cast<std::byte>(c));
        page.resize(26, std::byte{0});
        for (size_t i = 5; i < 22; ++i) page[i] = static_cast<std::byte>(draw() >> 24);
        page.push_back(static_cast<std::byte>(segments));
        size_t body = 0;
        for (size_t i = 0; i < segments; ++i) {
            const uint32_t l = k == 0 ? 255 : draw() >> 24;
            page.push_back(static_cast<std::byte>(l));
            body += l;
        }
        for (size_t i = 0; i < body; ++i) page.push_back(static_cast<std::byte>(draw() >> 24));
        if (k == 0) REQUIRE(page.size() == kOggMaxPageSize);
        const uint32_t before = ogg_page_crc(page);
        uint32_t old_sequence = 0;
        for (size_t i = 4; i-- > 0;) old_sequence = old_sequence << 8 | static_cast<uint8_t>(page[18 + i]);
        const uint32_t sequence = draw();
        put32le(page, 18, sequence);
        CHECK(ogg_crc_after_renumbering(before, old_sequence, sequence, static_cast<uint32_t>(page.size())) == ogg_page_crc(page));
    }
}

TEST_CASE("verify ogg: a fault in the planned pages is found", "[ogg-write][verify]") {
    const Bytes& b = vectors().inputs.at("vorbis");
    const MemorySource src(b);
    const Done d = lay_out(b, 140000, config_of(0));
    REQUIRE(d.status == AG4_OK);
    const std::vector<OggPage> pages = pages_of(d.file);
    REQUIRE(pages.size() == pages_of(b).size() + 2);
    const auto verdict = [&](const Bytes& file) { return status_of([&] { verify_ogg_pages(with_bytes(d.plan, d.file, file), src, d.model, Limits()); }); };
    CHECK(verdict(d.file) == AG4_OK);
    const OggPage& last_of_comment = pages[3];
    REQUIRE(last_of_comment.granule == 0);
    const auto spoiled = [&](const OggPage& p, uint64_t at, uint8_t value, bool sealed) {
        Bytes f = d.file;
        f.at(static_cast<size_t>(p.offset + at)) = static_cast<std::byte>(value);
        if (sealed) seal(f, p);
        return verdict(f);
    };
    for (size_t i = 1; i < pages.size(); ++i) {
        INFO("page " << i);
        CHECK(spoiled(pages[i], 18, 99, true) == AG4_INTERNAL);                                        // the number
        CHECK(spoiled(pages[i], 22, static_cast<uint8_t>(pages[i].crc + 1), false) == AG4_INTERNAL);   // the checksum
    }
    CHECK(spoiled(last_of_comment, 6, 7, true) == AG4_INTERNAL);                        // the granule position
    for (size_t i = 1; i <= 3; ++i) {
        INFO("page " << i);
        CHECK(spoiled(pages[i], 5, pages[i].flags ^ kOggFlagContinued, true) == AG4_INTERNAL);
        CHECK(spoiled(pages[i], 5, pages[i].flags ^ kOggFlagEos, true) == AG4_INTERNAL);
        CHECK(spoiled(pages[i], 5, pages[i].flags ^ kOggFlagBos, true) == AG4_INTERNAL);
    }
    SECTION("the end of a packet") {
        Bytes f = d.file;
        const size_t table = static_cast<size_t>(last_of_comment.offset + 27), n = last_of_comment.segment_count;
        REQUIRE(f[table + n - 2] == std::byte{255});
        std::swap(f[table + n - 1], f[table + n - 2]);   // the setup packet of 700 bytes becomes two
        seal(f, last_of_comment);
        CHECK(verdict(f) == AG4_INTERNAL);
    }
    SECTION("a page that was not renumbered") {
        WritePlan plan = d.plan;
        const auto it = std::find_if(plan.steps.rbegin(), plan.steps.rend(), [](const Step& s) { return s.kind == StepKind::Emit; });
        REQUIRE(it->bytes.size() == 8);
        *it = copy_step(it->source, RangeKind::ContainerMeta);
        CHECK(status_of([&] { verify_ogg_pages(plan, src, d.model, Limits()); }) == AG4_INTERNAL);
    }
}

TEST_CASE("verify ogg: a page of another stream that is written over", "[ogg-write][verify]") {
    const Bytes& b = vectors().inputs.at("group");
    const MemorySource src(b);
    const Done d = lay_out(b, 900, config_of(0));
    REQUIRE(d.status == AG4_OK);
    WritePlan plan = d.plan;
    // the first page of the other stream is copied; the plan writes the same page with one other byte instead
    const OggPage first = pages_of(b).front();
    REQUIRE(first.serial == 7);
    Bytes page(b.begin(), b.begin() + first.page_size);
    page.at(first.page_size - 1) = std::byte{1};
    seal(page, first);
    Step& s = plan.steps.front();
    REQUIRE(s.kind == StepKind::Copy);
    REQUIRE(s.source.length > first.page_size);
    s.source = {first.end(), s.source.length - first.page_size};
    plan.steps.insert(plan.steps.begin(), emit_step({0, first.page_size}, RangeKind::ContainerMeta, page));
    CHECK(status_of([&] { verify_ogg_pages(plan, src, d.model, Limits()); }) == AG4_INTERNAL);
}

TEST_CASE("verify ogg: the first page of a stream behind a further page of another one", "[ogg-write][verify]") {
    const Bytes& b = vectors().inputs.at("two_begin");
    const std::vector<OggPage> p = pages_of(b);
    REQUIRE(p[1].bos);
    const MemorySource src(b);
    const FileModel model = read_ogg(src, ReaderOptions());
    const auto part = [&](size_t i) { return Bytes(b.begin() + static_cast<std::ptrdiff_t>(p[i].offset), b.begin() + static_cast<std::ptrdiff_t>(p[i].end())); };
    Bytes swapped = part(2);
    const Bytes second = part(1);
    swapped.insert(swapped.end(), second.begin(), second.end());
    WritePlan plan;
    plan.old_size = b.size();
    plan.steps = {copy_step({0, p[1].offset}, RangeKind::Audio), emit_step({p[1].offset, p[2].end() - p[1].offset}, RangeKind::Tag, swapped),
                  copy_step({p[2].end(), b.size() - p[2].end()}, RangeKind::Audio)};
    CHECK(status_of([&] { verify_ogg_pages(plan, src, model, Limits()); }) == AG4_INTERNAL);
}

TEST_CASE("verify ogg: the metadata packets of a FLAC stream", "[ogg-write][verify]") {
    const Bytes& b = vectors().inputs.at("pic_first");   // comment, SEEKTABLE, PICTURE, PADDING
    const MemorySource src(b);
    const FileModel model = read_ogg(src, ReaderOptions());
    std::vector<Bytes> packets;
    for (OggFlacPacket& p : read_ogg_flac_metadata(src, model, Limits())) packets.push_back(std::move(p.bytes));
    REQUIRE(packets.size() == 4);
    const auto verdict = [&](const std::vector<Bytes>& wanted, bool pictures, const std::function<void(Bytes&)>& spoil) {
        WritePlan plan;
        plan.old_size = b.size();
        plan.steps = lay_out_ogg_flac(src, model, wanted, config_of(0)).steps;
        plan.ogg_pictures_changed = pictures;
        const Bytes file = apply_plan(plan, b);
        Bytes other = file;
        if (spoil) {
            spoil(other);
            for (const OggPage& p : pages_of(file)) seal(other, p);
        }
        return status_of([&] { verify_ogg_pages(with_bytes(plan, file, other), src, model, Limits()); });
    };
    std::vector<Bytes> without = packets;
    without.erase(without.begin() + 2);
    CHECK(verdict(without, true, {}) == AG4_OK);
    CHECK(verdict(without, false, {}) == AG4_INTERNAL);                                                  // a picture goes, and the plan does not say so
    CHECK(verdict({packets[0], packets[2], packets[3]}, true, {}) == AG4_INTERNAL);                      // the SEEKTABLE went
    CHECK(verdict({packets[1], packets[2], packets[3]}, true, {}) == AG4_INTERNAL);                      // the comment went
    CHECK(verdict(without, true, [](Bytes& f) { f.at(28 + 8) = std::byte{4}; }) == AG4_INTERNAL);        // the count
    const auto flag_of = [](Bytes& f) -> std::byte& {
        const OggPage p = pages_of(f).at(1);
        return f.at(static_cast<size_t>(p.end()) - 44);   // the PADDING block of 40 bytes ends the page
    };
    CHECK(verdict(without, true, [&](Bytes& f) { flag_of(f) = std::byte{0x01}; }) == AG4_INTERNAL);      // the flag of the last block
    CHECK(verdict(without, true, [&](Bytes& f) { flag_of(f) = std::byte{0x82}; }) == AG4_INTERNAL);      // the type of a block
}
