// SPDX-License-Identifier: LGPL-2.1-or-later
// Step 8a, Task 4: the layout of an MP4 file whose `ilst` changes.  The expected files are those of the reference (tests/data/mp4_write/vectors.txt), by their
// SHA-256; every plan also passes the verifier of the positions, which shares no code with the layout.
#include "catch2/catch_amalgamated.hpp"

#include "digest/hashes.hpp"
#include "formats/mp4_box.hpp"
#include "support/mp4_vectors.hpp"
#include "support/write_checks.hpp"
#include "write/mp4_layout.hpp"
#include "write/verify_mp4.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace ag4;
using namespace writecheck;
namespace mv = testsupport::mp4v;

namespace {

const Bytes& input(const std::string& name) { return mv::vectors().inputs.at(name); }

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
size_t box_at(const Bytes& b, const char* type, size_t n = 0) {
    for (size_t i = 4; i + 4 <= b.size(); ++i)
        if (get32(b, i) == fourcc(type) && n-- == 0) return i - 4;
    throw std::runtime_error(std::string("no box ") + type);
}
Bytes box(const char* type, const Bytes& payload) {
    Bytes b(8);
    put32(b, 0, static_cast<uint32_t>(8 + payload.size()));
    put32(b, 4, fourcc(type));
    b.insert(b.end(), payload.begin(), payload.end());
    return b;
}

ConfigValues config_of(int64_t padding, int64_t max_padding, WriteStrategy strategy = WriteStrategy::Auto) {
    ConfigValues c;
    // AG4 takes no padding above MaxPadding; so the others are 0 here
    for (const int32_t other : {AG4_OPT_PADDING_ID3V2, AG4_OPT_PADDING_FLAC, AG4_OPT_PADDING_ASF, AG4_OPT_PADDING_OPUS_TAGS, AG4_OPT_PADDING_RIFF}) c.assign_int(other, 0);
    c.assign_int(AG4_OPT_PADDING_MP4, padding);
    c.assign_int(AG4_OPT_MAX_PADDING, max_padding);
    c.assign_int(AG4_OPT_WRITE, static_cast<int64_t>(strategy));
    c.validate();
    return c;
}

// The box at a path of the vectors ("moov/trak/udta/meta/ilst", name[n] for a further sibling).
std::optional<ByteRange> find_path(const ByteSource& src, const std::string& path) {
    Budget budget{Limits()};
    const Mp4Walk walk = walk_boxes(src, {0, src.size()}, 0, 0, Limits(), budget);
    const std::vector<Mp4Box>* level = &walk.boxes;
    const Mp4Box* found = nullptr;
    for (const std::string& part : mv::split(path, '/')) {
        const size_t bracket = part.find('[');
        size_t n = bracket == std::string::npos ? 0 : std::stoul(part.substr(bracket + 1));
        found = nullptr;
        for (const Mp4Box& b : *level)
            if (mp4_type_name(b.type) == part.substr(0, bracket) && n-- == 0) {
                found = &b;
                break;
            }
        if (found == nullptr) return std::nullopt;
        level = &found->children;
    }
    return found->range;
}

struct Done {
    ag4_status status = AG4_OK;
    std::string message;
    WritePlan plan;
    Bytes file;
    std::string mode() const { return plan.mode == PlanMode::InPlace ? "in-place" : "rebuild"; }
};

Done lay_out(const Bytes& b, std::vector<Mp4Rewrite> rewrites, const ConfigValues& config, Mp4Around around = {}) {
    Done d;
    const MemorySource src(b);
    d.plan.old_size = b.size();
    d.status = status_of([&] { lay_out_mp4(d.plan, src, std::move(rewrites), std::move(around), config); }, &d.message);
    if (d.status != AG4_OK) return d;
    std::string wrong;
    const ag4_status verdict = status_of([&] { verify_mp4_positions(d.plan, src, Limits()); }, &wrong);
    INFO(wrong);
    CHECK(verdict == AG4_OK);
    CHECK((d.plan.mode == PlanMode::Rebuild || d.plan.in_place_capable()));
    d.file = apply_plan(d.plan, b);
    return d;
}

Mp4Rewrite rewrite(const Bytes& b, const std::string& path, Bytes ilst) {
    const MemorySource src(b);
    const std::optional<ByteRange> at = find_path(src, path);
    return Mp4Rewrite{at ? Mp4Place{*at} : Mp4Place{{}, Mp4New::MovieIlst}, std::move(ilst)};
}

const std::string kMovieList = "moov/udta/meta/ilst";
const mv::FileCase& file_case(const std::string& name) {
    for (const mv::FileCase& c : mv::vectors().files)
        if (c.name == name) return c;
    throw std::runtime_error("no case " + name);
}

std::string sha(const Bytes& b) {
    Sha256 h;
    h.update(b);
    const std::vector<std::byte> d = h.finish();
    std::string hex = testsupport::mp4b::hex_of(d);
    for (char& c : hex) c = c >= 'A' && c <= 'F' ? static_cast<char>(c - 'A' + 'a') : c;
    return hex;
}

}  // namespace

TEST_CASE("mp4 layout: every file case of the reference, byte for byte", "[mp4-write][layout]") {
    size_t in_place = 0, rebuilt = 0, refused = 0, left_out = 0;
    for (const mv::FileCase& c : mv::vectors().files) {
        INFO(c.name);
        const Bytes& b = input(c.input);
        const bool refusal = c.result.starts_with("AG4_");
        const MemorySource src(b);
        const std::optional<ByteRange> old = find_path(src, c.path);
        if ((refusal && c.ilst.empty()) || (!old && c.ilst.empty()) || (old && slice(b, old->offset, old->length) == c.ilst)) {   // refused by the codec, or nothing to lay out
            ++left_out;
            continue;
        }
        // The list of another handler is no iTunes metadata: the reader gives it another type, and the caller asks for a new one.
        Mp4Rewrite r = rewrite(b, c.path, c.ilst);
        if (c.input == "other_handler") r.place = {{}, Mp4New::MovieIlst};
        const Done d = lay_out(b, {r}, config_of(c.padding, c.max_padding));
        INFO(d.message);
        if (refusal) {
            CHECK(c.result == (d.status == AG4_UNSUPPORTED ? "AG4_UNSUPPORTED" : ag4_status_name(d.status)));
            ++refused;
            continue;
        }
        REQUIRE(d.status == AG4_OK);
        CHECK(d.mode() == c.result);
        CHECK(d.file.size() == c.length);
        CHECK(sha(d.file) == c.sha256);
        ++(d.plan.mode == PlanMode::InPlace ? in_place : rebuilt);
    }
    WARN(in_place << " in place, " << rebuilt << " rebuilt, " << refused << " refused, " << left_out << " without a layout");
    CHECK(in_place > 100);
    CHECK(rebuilt > 100);
    CHECK(refused > 5);
}

namespace {

Mp4Rewrite rewrite_8b(const mv::Rewrite8b& r) {
    Mp4Rewrite out;
    out.box = r.box;
    if (r.place == "new:ilst") out.place.create = Mp4New::MovieIlst;
    else if (r.place == "new:udta") out.place.create = Mp4New::MovieUserData;
    else if (r.place == "new:meta") {
        // the reference gives the content of the `meta` with its `hdlr` of 33 bytes, behind version and flags for ID32
        const bool id32 = get32(r.box, 0) == 0;
        out.place.create = Mp4New::MovieMeta;
        out.place.handler = fourcc(id32 ? "ID32" : "mdta");
        out.box.erase(out.box.begin(), out.box.begin() + (id32 ? 37 : 33));
    } else {
        const std::vector<std::string> ends = mv::split(r.place, '-');
        out.place.boxes.offset = std::stoull(ends.at(0));
        out.place.boxes.length = std::stoull(ends.at(1)) - out.place.boxes.offset;
    }
    return out;
}

}  // namespace

TEST_CASE("mp4 layout: every file case of the other metadata, byte for byte", "[mp4-write][layout]") {   // step 8b
    size_t in_place = 0, rebuilt = 0, refused = 0, left_out = 0, taken = 0;
    for (const mv::Vectors8b* v : {&mv::vectors_8b(), &mv::vectors_8c()})
    for (const mv::FileCase8b& c : v->files) {
        if (c.rewrites.empty()) {   // refused before the layout, or nothing to lay out
            ++left_out;
            continue;
        }
        INFO(c.name);
        const Bytes& b = v->inputs.at(c.input);
        const auto check = [&](const std::vector<Mp4Rewrite>& rewrites) {
            const Done d = lay_out(b, rewrites, config_of(std::min(c.padding, c.max_padding), c.max_padding));
            INFO(d.message);
            if (c.result.starts_with("AG4_")) {
                CHECK(d.status == mv::status_named(c.result));
                return;
            }
            REQUIRE(d.status == AG4_OK);
            CHECK(d.mode() == c.result);
            CHECK(d.file.size() == c.length);
            CHECK(sha(d.file) == c.sha256);
        };
        std::vector<Mp4Rewrite> rewrites;
        for (const mv::Rewrite8b& r : c.rewrites) rewrites.push_back(rewrite_8b(r));
        if (c.name.starts_with("remove_mdta_and_new_ilst")) rewrites.at(0).removed = true;   // the planner's to say: a set without a new tag of the kind
        // the order of several new runs of user data is the planner's: the QuickTime texts first (S19)
        std::stable_sort(rewrites.begin(), rewrites.end(), [](const Mp4Rewrite& x, const Mp4Rewrite& y) {
            const auto second = [](const Mp4Rewrite& r) { return r.place.create == Mp4New::MovieUserData && r.box.size() > 4 && r.box[4] != std::byte{0xA9}; };
            return !second(x) && second(y);
        });
        check(rewrites);
        ++(c.result == "in-place" ? in_place : c.result == "rebuild" ? rebuilt : refused);
        // a new `mdta` tag over a `keys` and an `ilst` without an item: the layout finds that place itself (S31)
        if (c.tags.size() != 1 || c.tags[0].kind != "mdta" || c.tags[0].where != "new" || c.rewrites[0].place.starts_with("new")) continue;
        const Bytes& now = c.rewrites[0].box;
        const size_t keys = box_at(now, "keys"), ilst = box_at(now, "ilst");
        Bytes two = slice(now, keys, get32(now, keys));
        const Bytes list = slice(now, ilst, get32(now, ilst));
        two.insert(two.end(), list.begin(), list.end());
        check({Mp4Rewrite{{{}, Mp4New::MovieMeta, fourcc("mdta")}, two}});
        ++taken;
    }
    WARN(in_place << " in place, " << rebuilt << " rebuilt, " << refused << " refused, " << left_out << " without a layout, " << taken << " in empty boxes");
    CHECK(in_place > 100);
    CHECK(rebuilt > 100);
    CHECK(taken > 2);
}

namespace {

// `head` and then zero bytes, computed.
class SparseSource final : public ByteSource {
public:
    SparseSource(const Bytes& head, uint64_t zeros) : head_(head), zeros_(zeros) {}
    uint64_t size() const override { return head_.size() + zeros_; }
    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
        if (offset >= size()) return 0;
        const size_t n = static_cast<size_t>(std::min<uint64_t>(dst.size(), size() - offset));
        for (size_t i = 0; i < n; ++i) dst[i] = offset + i < head_.size() ? head_[static_cast<size_t>(offset + i)] : std::byte{0};
        return n;
    }

private:
    const Bytes& head_;
    uint64_t zeros_;
};

}  // namespace

TEST_CASE("mp4 layout: positions at the 4 GiB limit, stco becomes co64", "[mp4-write][layout]") {
    REQUIRE(mv::vectors().sparse.size() == 5);
    for (const mv::SparseCase& c : mv::vectors().sparse) {
        INFO(c.name);
        const SparseSource src(c.head, c.zeros);
        // the new list: that of the reference's new head
        const SparseSource expected(c.new_head, c.zeros);
        const ByteRange list = *find_path(expected, kMovieList);
        WritePlan plan;
        plan.old_size = src.size();
        lay_out_mp4(plan, src, {Mp4Rewrite{{*find_path(src, kMovieList)}, slice(c.new_head, list.offset, list.length)}}, {}, config_of(c.padding, 1 << 20));
        verify_mp4_positions(plan, src, Limits());
        CHECK((plan.mode == PlanMode::InPlace ? "in-place" : "rebuild") == c.mode);
        CHECK(plan.new_size() == expected.size());
        Bytes head;
        for (const Step& s : plan.steps) {
            if (s.kind == StepKind::Emit) head.insert(head.end(), s.bytes.begin(), s.bytes.end());
            if (s.kind != StepKind::Copy) continue;
            for (uint64_t p = s.source.offset; p < std::min<uint64_t>(s.source.end(), c.head.size()); ++p) head.push_back(c.head[static_cast<size_t>(p)]);
        }
        CHECK(head == c.new_head);
        for (const Step& s : plan.steps) CHECK(s.bytes.size() < 4096);   // only headers and tables are written anew
    }
}

TEST_CASE("mp4 layout: two lists in one set are the reference applied twice", "[mp4-write][layout]") {
    // movie_and_track: a list in the movie and one in the track, which has 40 bytes of room.  A step of the reference is a vector; the second one is laid out on its result.
    const Bytes b = input("movie_and_track");
    const std::string track = "moov/trak/udta/meta/ilst";
    const Bytes movie_text = file_case("movie_and_track/movie_changed").ilst;
    for (const char* name : {"movie_and_track/text", "movie_and_track/shorter", "movie_and_track/removal", "movie_and_track/fit", "movie_and_track/one_byte_more"}) {
        INFO(name);
        const Bytes track_list = file_case(name).ilst;
        const ConfigValues config = config_of(64, 1 << 20);
        const Done one = lay_out(b, {rewrite(b, track, track_list)}, config);
        REQUIRE(sha(one.file) == file_case(name).sha256);
        const Done two = lay_out(one.file, {rewrite(one.file, kMovieList, movie_text)}, config);
        for (const bool swapped : {false, true}) {   // the order of the calls does not matter
            std::vector<Mp4Rewrite> both{rewrite(b, track, track_list), rewrite(b, kMovieList, movie_text)};
            if (swapped) std::swap(both[0], both[1]);
            const Done d = lay_out(b, both, config);
            REQUIRE(d.status == AG4_OK);
            CHECK(d.file == two.file);
        }
    }
}

TEST_CASE("mp4 layout: the strategies", "[mp4-write][layout]") {
    const mv::FileCase roomy = file_case("front_room/text");
    const Bytes b = input("front_room");
    const Done always = lay_out(b, {rewrite(b, kMovieList, roomy.ilst)}, config_of(10, 1 << 20, WriteStrategy::AlwaysRebuild));
    REQUIRE(always.status == AG4_OK);
    CHECK(always.mode() == "rebuild");
    const size_t list = box_at(always.file, "ilst");
    CHECK(get32(always.file, list + get32(always.file, list)) == 18);   // the free with a payload of PaddingMp4
    CHECK(lay_out(b, {rewrite(b, kMovieList, roomy.ilst)}, config_of(10, 1 << 20, WriteStrategy::InPlaceOnly)).mode() == "in-place");
    const Bytes full = input("front_noroom");
    const Done only = lay_out(full, {rewrite(full, kMovieList, file_case("front_noroom/text").ilst)}, config_of(10, 1 << 20, WriteStrategy::InPlaceOnly));
    CHECK(only.status == AG4_UNSUPPORTED);
    CHECK(only.message.find("InPlaceOnly") != std::string::npos);
    CHECK(only.message.find("are free in its place") != std::string::npos);
    // a file with several `moov` keeps its layout whatever the strategy: AlwaysRebuild writes it through a temporary file
    const Bytes two = input("two_moov"), same = file_case("two_moov/shorter").ilst;
    const Done kept = lay_out(two, {rewrite(two, kMovieList, same)}, config_of(64, 1 << 20, WriteStrategy::AlwaysRebuild));
    INFO(kept.message);
    REQUIRE(kept.status == AG4_OK);
    CHECK(kept.mode() == "rebuild");
    CHECK(kept.file.size() == two.size());
}

TEST_CASE("mp4 layout: a refusal names its reason", "[mp4-write][layout]") {
    const Bytes b = input("two_moov");
    const Done d = lay_out(b, {rewrite(b, kMovieList, box("ilst", Bytes(5000)))}, config_of(64, 1 << 20));
    INFO(d.message);
    CHECK(d.status == AG4_UNSUPPORTED);
    CHECK(d.message.find("several 'moov'") != std::string::npos);
    CHECK(d.message.find("bytes are") == std::string::npos);
    CHECK(d.message.find("are free in its place") != std::string::npos);
    CHECK(lay_out(b, {Mp4Rewrite{{ByteRange{12, 8}}, box("ilst", {})}}, config_of(64, 1 << 20)).status == AG4_UNSUPPORTED);
    // a position behind the end of the file cannot follow a rebuild
    Bytes behind = input("front_noroom");
    const size_t at = box_at(behind, "stco") + 16;
    put32(behind, at, static_cast<uint32_t>(behind.size()) + 5);
    const Done e = lay_out(behind, {rewrite(behind, kMovieList, file_case("front_noroom/text").ilst)}, config_of(64, 1 << 20));
    CHECK(e.status == AG4_UNSUPPORTED);
    CHECK(e.message.find("moov/trak/mdia/minf/stbl/stco: the position " + std::to_string(behind.size() + 5)) != std::string::npos);
}

TEST_CASE("mp4 layout: bytes that form no box are kept", "[mp4-write][layout]") {
    const Bytes junk = mb::cat({Bytes(4, std::byte{0x41}), Bytes(12, std::byte{0x42})});   // a size far behind the file
    const Bytes list = file_case("front_noroom/text").ilst;
    const Bytes b = input("front_noroom");
    const Bytes expected = lay_out(b, {rewrite(b, kMovieList, list)}, config_of(64, 1 << 20)).file;
    {   // behind the last box
        const Bytes with = mb::cat({b, junk});
        const Done d = lay_out(with, {rewrite(with, kMovieList, list)}, config_of(64, 1 << 20));
        INFO(d.message);
        REQUIRE(d.status == AG4_OK);
        CHECK(d.file == mb::cat({expected, junk}));
    }
    const auto grown = [&](const char* parent) {   // at the end of `moov` (and of `parent`, the last box in it), every position 16 higher
        Bytes with = b;
        const size_t moov = box_at(with, "moov"), end = moov + get32(with, moov);
        with.insert(with.begin() + static_cast<std::ptrdiff_t>(end), junk.begin(), junk.end());
        put32(with, moov, get32(with, moov) + 16);
        if (std::string(parent) != "moov") put32(with, box_at(with, parent), get32(with, box_at(with, parent)) + 16);
        const size_t stco = box_at(with, "stco");
        for (size_t i = 0; i < get32(with, stco + 12); ++i) put32(with, stco + 16 + 4 * i, get32(with, stco + 16 + 4 * i) + 16);
        return with;
    };
    {   // in the user data
        const Bytes with = grown("udta");
        const Done d = lay_out(with, {rewrite(with, kMovieList, list)}, config_of(64, 1 << 20));
        INFO(d.message);
        REQUIRE(d.status == AG4_OK);
        CHECK(d.file.size() == expected.size() + 16);
        const size_t udta = box_at(d.file, "udta");
        CHECK(slice(d.file, udta + get32(d.file, udta) - 16, 16) == junk);
    }
    {   // in the movie: a table of positions may lie there unread
        const Bytes with = grown("moov");
        const Done d = lay_out(with, {rewrite(with, kMovieList, list)}, config_of(64, 1 << 20));
        CHECK(d.status == AG4_UNSUPPORTED);
        CHECK(d.message.find("moov: the box is damaged") != std::string::npos);
        // in place nothing moves
        CHECK(lay_out(with, {rewrite(with, kMovieList, {})}, config_of(64, 1 << 20)).status == AG4_OK);
    }
}

TEST_CASE("mp4 layout: tags in front move every position", "[mp4-write][layout]") {
    const Bytes tag = mb::cat({mb::text("ID3"), Bytes(2, std::byte{3}), Bytes(4), Bytes(1, std::byte{10}), Bytes(10)});
    for (const char* name : {"video_chapters", "iloc_v1", "saio_v1", "several_mdat", "fragmented"}) {
        INFO(name);
        const Bytes b = input(name);
        Mp4Around around;
        around.boxes = {0, b.size()};
        around.front.push_back(emit_step({0, 0}, RangeKind::Tag, tag));
        const Done d = lay_out(b, {}, config_of(64, 1 << 20), around);
        INFO(d.message);
        REQUIRE(d.status == AG4_OK);
        CHECK(d.mode() == "rebuild");
        CHECK(d.file.size() == b.size() + tag.size());
    }
    Mp4Around around;
    around.boxes = {0, input("two_moov").size()};
    around.front.push_back(emit_step({0, 0}, RangeKind::Tag, tag));
    CHECK(lay_out(input("two_moov"), {}, config_of(64, 1 << 20), around).status == AG4_UNSUPPORTED);
}

namespace {

namespace xb = testsupport::mp4b;

// A source that counts the bytes it gives.
class Counted final : public ByteSource {
public:
    explicit Counted(const Bytes& b) : inner_(b) {}
    uint64_t size() const override { return inner_.size(); }
    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
        const size_t n = inner_.read_at(offset, dst);
        read_ += n;
        return n;
    }
    uint64_t read() const { return read_; }

private:
    MemorySource inner_;
    mutable uint64_t read_ = 0;
};

// `more` stands behind the last child of the box at `at`, whose parents `up` grow with it.
Bytes with_child(Bytes b, const std::vector<size_t>& up, const Bytes& more) {
    const size_t end = up.back() + get32(b, up.back());
    for (const size_t at : up) put32(b, at, get32(b, at) + static_cast<uint32_t>(more.size()));
    b.insert(b.begin() + static_cast<std::ptrdiff_t>(end), more.begin(), more.end());
    return b;
}

}  // namespace

TEST_CASE("mp4 layout: many tables of one track read its descriptions once", "[mp4-write][layout]") {   // the review of 2026-12-25: quadratic
    Bytes refs = xb::u32(20000), tables;
    for (int i = 0; i < 20000; ++i) xb::append(refs, xb::full_box("url ", 0, 1));
    for (int i = 0; i < 400; ++i) xb::append(tables, xb::full_box("stco", 0, 0, xb::u32(0)));
    const Bytes track = xb::box("trak", xb::box("mdia", xb::box("minf", xb::cat({xb::box("dinf", xb::full_box("dref", 0, 0, refs)), xb::box("stbl", tables)}))));
    const Bytes plain = input("behind_mdat");   // the moov is the last box: no position moves
    const Bytes b = with_child(plain, {box_at(plain, "moov")}, track);
    const Counted src(b);
    WritePlan plan;
    plan.old_size = b.size();
    lay_out_mp4(plan, src, {rewrite(b, kMovieList, file_case("behind_mdat/text").ilst)}, {}, config_of(64, 1 << 20));
    CHECK(src.read() < 4 * b.size() + (1 << 20));
    const uint64_t before = src.read();
    verify_mp4_positions(plan, src, Limits());
    CHECK(src.read() - before < 8 * b.size() + (4 << 20));
}

TEST_CASE("mp4 layout: a large room is not written, only its header", "[mp4-write][layout]") {   // the review of 2026-12-25: 300 MB in memory, and refused by the limit
    const size_t large = 5 << 20;
    const Bytes room = box("free", Bytes(large - 8, std::byte{0x5A}));
    const auto emitted = [](const WritePlan& p) {
        size_t n = 0;
        for (const Step& s : p.steps) n += s.bytes.size();
        return n;
    };
    const auto with_room = [&](const std::string& name) {   // behind the moov
        const Bytes& b = input(name);
        const size_t at = box_at(b, "moov") + get32(b, box_at(b, "moov"));
        Bytes out = xb::cat({Bytes(b.begin(), b.begin() + static_cast<std::ptrdiff_t>(at)), room, Bytes(b.begin() + static_cast<std::ptrdiff_t>(at), b.end())});
        for (size_t i = 0; i < 3; ++i) put32(out, box_at(out, "stco") + 16 + 4 * i, get32(out, box_at(out, "stco") + 16 + 4 * i) + static_cast<uint32_t>(large));
        return out;
    };
    const Bytes list = file_case("fragmented_noroom/text").ilst;
    for (const char* name : {"fragmented_noroom", "fragmented_no_udta"}) {
        INFO(name);
        const Bytes b = with_room(name);
        const Done d = lay_out(b, {rewrite(b, kMovieList, list)}, config_of(64, 1 << 24));
        INFO(d.message);
        REQUIRE(d.status == AG4_OK);
        CHECK(d.mode() == "in-place");
        CHECK(d.file.size() == b.size());
        CHECK(emitted(d.plan) < 4096);
        const MemorySource now(d.file);
        const std::optional<ByteRange> at = find_path(now, kMovieList);
        REQUIRE(at);
        CHECK(slice(d.file, at->offset, at->length) == list);
        const size_t behind = static_cast<size_t>(at->end());
        CHECK(get32(d.file, behind + 4) == fourcc("free"));
        CHECK(get32(d.file, behind) > large - 1024);
    }
    // the old list inside the new free box is overwritten, also when the room in front of it is taken
    const Bytes old_title = xb::text("Old title");
    const Bytes shorter = box("ilst", xb::box(xb::cc("nam"), xb::box("data", xb::cat({xb::u32(1), xb::u32(0), xb::text("T")}))));
    const Bytes b = with_room("fragmented_noroom");
    const Done d = lay_out(b, {rewrite(b, kMovieList, shorter)}, config_of(8, 1 << 24));   // the first way
    REQUIRE(d.status == AG4_OK);
    CHECK(std::search(d.file.begin(), d.file.end(), old_title.begin(), old_title.end()) == d.file.end());
}

TEST_CASE("mp4 layout: the room behind the movie goes to one list", "[mp4-write][layout]") {
    // the list of a track ends the movie, which has no user data: the track's list and a new one of the movie both could take the room
    Bytes list_box = file_case("movie_and_track/text").ilst;
    const Bytes meta = xb::full_box("meta", 0, 0, xb::cat({xb::full_box("hdlr", 0, 0, xb::cat({xb::u32(0), xb::text("mdirappl"), xb::zeros(9)})), list_box}));
    const Bytes plain = input("no_udta_room_behind");
    const Bytes b = with_child(plain, {box_at(plain, "moov"), box_at(plain, "trak")}, box("udta", meta));
    Bytes moved = b;   // the sound moved with the track's new box
    for (size_t i = 0; i < 3; ++i) put32(moved, box_at(moved, "stco") + 16 + 4 * i, get32(moved, box_at(moved, "stco") + 16 + 4 * i) + static_cast<uint32_t>(b.size() - plain.size()));
    const Bytes longer = file_case("movie_and_track/one_byte_more").ilst;
    REQUIRE(longer != list_box);
    const Bytes fresh = file_case("no_udta/text").ilst;
    const Done d = lay_out(moved, {rewrite(moved, "moov/trak/udta/meta/ilst", xb::cat({longer})), Mp4Rewrite{{{}, Mp4New::MovieIlst}, fresh}}, config_of(64, 1 << 20));
    INFO(d.message);
    REQUIRE(d.status == AG4_OK);
    const MemorySource now(d.file);
    const std::optional<ByteRange> track = find_path(now, "moov/trak/udta/meta/ilst"), movie = find_path(now, kMovieList);
    REQUIRE(track);
    REQUIRE(movie);
    CHECK(slice(d.file, track->offset, track->length) == longer);
    CHECK(slice(d.file, movie->offset, movie->length) == fresh);
}

// ---- step 8b: any run of boxes (S17 to S19, S32, S34 of the plan 2026-12-25-mp4-write-8b.md)

namespace {

// no_udta with `children` at the end of its `moov`, `behind` between the `moov` and the sound.
Bytes movie_with(const Bytes& children, const Bytes& behind = {}) {
    const Bytes plain = input("no_udta");
    Bytes b = children.empty() ? plain : with_child(plain, {box_at(plain, "moov")}, children);
    const size_t end = box_at(b, "moov") + get32(b, box_at(b, "moov"));
    b.insert(b.begin() + static_cast<std::ptrdiff_t>(end), behind.begin(), behind.end());
    for (size_t i = 0; i < 3; ++i) put32(b, box_at(b, "stco") + 16 + 4 * i, get32(b, box_at(b, "stco") + 16 + 4 * i) + static_cast<uint32_t>(b.size() - plain.size()));
    return b;
}
// "(c)a:12 free:8 titl:20": the children of the box at the path.
std::string shape(const Bytes& b, const std::string& path) {
    const MemorySource src(b);
    Budget budget{Limits()};
    const Mp4Walk walk = walk_boxes(src, {0, src.size()}, 0, 0, Limits(), budget);
    const std::vector<Mp4Box>* level = &walk.boxes;
    for (const std::string& part : mv::split(path, '/')) {
        const auto it = std::find_if(level->begin(), level->end(), [&](const Mp4Box& x) { return mp4_type_name(x.type) == part; });
        if (it == level->end()) return "no " + part;
        level = &it->children;
    }
    std::string out;
    for (const Mp4Box& x : *level) out += (out.empty() ? "" : " ") + (x.problem != Mp4Problem::None ? "?" : x.type >> 24 == 0xA9 ? "c" + mp4_type_name(x.type).substr(2) : mp4_type_name(x.type)) + ":" + std::to_string(x.range.length);
    return out;
}
Mp4Rewrite over(const Bytes& b, const Bytes& old, const Bytes& now) {
    const auto it = std::search(b.begin(), b.end(), old.begin(), old.end());
    REQUIRE(it != b.end());
    return {{ByteRange{static_cast<uint64_t>(it - b.begin()), old.size()}}, now};
}
Bytes cbox(const char* three, size_t payload) { return xb::box(xb::cc(three), Bytes(payload, std::byte{0x43})); }
Bytes asset(const char* type, size_t payload) { return box(type, Bytes(payload, std::byte{0x33})); }
Bytes room_box(size_t total) { return box("free", Bytes(total - 8)); }
bool holds(const Bytes& b, const Bytes& part) { return std::search(b.begin(), b.end(), part.begin(), part.end()) != b.end(); }
const std::string kUserData = "moov/udta";

}  // namespace

TEST_CASE("mp4 layout: a run of user data in place, in the free box in front of it and in a rebuild", "[mp4-write][layout]") {
    const Bytes run = xb::cat({cbox("nam", 20), cbox("ART", 10)}), titl = asset("titl", 12);
    const Bytes b = movie_with(box("udta", xb::cat({titl, run, room_box(40), xb::zeros(4)})));
    {   // the whole room behind the run
        const Done d = lay_out(b, {over(b, run, cbox("nam", 78))}, config_of(64, 1 << 20));
        REQUIRE(d.status == AG4_OK);
        CHECK(d.mode() == "in-place");
        CHECK(shape(d.file, kUserData).starts_with("titl:20 cnam:86"));
        CHECK(d.file.size() == b.size());
    }
    {
        const Done d = lay_out(b, {over(b, run, cbox("nam", 80))}, config_of(64, 1 << 20));
        REQUIRE(d.status == AG4_OK);
        CHECK(d.mode() == "rebuild");
        CHECK(shape(d.file, kUserData).starts_with("titl:20 cnam:88 free:72"));
        CHECK(slice(d.file, box_at(d.file, "udta") + get32(d.file, box_at(d.file, "udta")) - 4, 4) == xb::zeros(4));
    }
    const Bytes front = movie_with(box("udta", xb::cat({titl, room_box(30), run})));
    const Done d = lay_out(front, {over(front, run, cbox("nam", 50))}, config_of(64, 1 << 20));
    REQUIRE(d.status == AG4_OK);
    CHECK(d.mode() == "in-place");
    CHECK(shape(d.file, kUserData) == "titl:20 cnam:58 free:18");
    CHECK(lay_out(b, {{{ByteRange{box_at(b, "titl"), 21}}, titl}}, config_of(64, 1 << 20)).status == AG4_UNSUPPORTED);   // no whole boxes
}

TEST_CASE("mp4 layout: two runs of one kind never come to touch", "[mp4-write][layout]") {   // S18
    const Bytes one = cbox("nam", 20), other = cbox("ART", 10), titl = asset("titl", 12);
    const Bytes between = movie_with(box("udta", xb::cat({one, titl, other})));
    const auto always = [](int64_t padding) { return config_of(padding, 1 << 20, WriteStrategy::AlwaysRebuild); };
    CHECK(shape(lay_out(between, {over(between, titl, {})}, always(0)).file, kUserData) == "cnam:28 free:8 cART:18");
    const Bytes last = movie_with(box("udta", xb::cat({one, titl})));
    CHECK(shape(lay_out(last, {over(last, titl, {})}, always(0)).file, kUserData) == "cnam:28");   // nothing to keep apart
    const Bytes apart = movie_with(box("udta", xb::cat({one, room_box(30), other})));
    {   // the room behind the first run is not filled up
        const Done full = lay_out(apart, {over(apart, one, cbox("nam", 50))}, config_of(0, 1 << 20));
        CHECK(full.mode() == "rebuild");
        CHECK(shape(full.file, kUserData) == "cnam:58 free:8 cART:18");
        const Done rest = lay_out(apart, {over(apart, one, cbox("nam", 42))}, config_of(0, 1 << 20));
        CHECK(rest.mode() == "in-place");
        CHECK(shape(rest.file, kUserData) == "cnam:50 free:8 cART:18");
    }
    {   // the second one does not move forward
        const Done d = lay_out(apart, {over(apart, other, cbox("ART", 30))}, config_of(0, 1 << 20));
        CHECK(d.mode() == "rebuild");
        CHECK(shape(d.file, kUserData) == "cnam:28 free:30 cART:38");
    }
    {   // one run takes the room, the one behind it goes
        const Bytes b = movie_with(box("udta", xb::cat({one, room_box(16), titl, other})));
        const Done d = lay_out(b, {over(b, titl, {}), over(b, one, cbox("nam", 36))}, always(0));
        CHECK(shape(d.file, kUserData) == "cnam:44 free:8 cART:18");
    }
}

TEST_CASE("mp4 layout: two changes beside one free box, in both orders of the calls", "[mp4-write][layout]") {   // Review Focus 3
    const Bytes text = cbox("nam", 20), titl = asset("titl", 12);
    const Bytes b = movie_with(box("udta", xb::cat({text, room_box(40), titl})));
    struct Case { size_t text, titl; const char *mode, *shape; };
    const std::vector<Case> cases = {
        {30, 30, "rebuild", "cnam:38 free:30 titl:38 free:24"},   // the first one took the room
        {60, 12, "in-place", "cnam:68 titl:20"},
        {0, 52, "in-place", "free:28 titl:60"},                   // it left the `free` to the second one
        {0, 0, "in-place", "free:28 free:40 free:20"},
    };
    for (const Case& c : cases)
        for (const bool swapped : {false, true}) {
            INFO(c.shape);
            const Bytes new_text = c.text == 0 ? Bytes() : cbox("nam", c.text), new_titl = c.titl == 0 ? Bytes() : asset("titl", c.titl);
            std::vector<Mp4Rewrite> r{over(b, text, new_text)};
            if (c.titl != 12) r.push_back(over(b, titl, new_titl));
            if (swapped) std::reverse(r.begin(), r.end());
            const Done d = lay_out(b, r, config_of(16, 1 << 20));
            INFO(d.message);
            REQUIRE(d.status == AG4_OK);
            CHECK(d.mode() == c.mode);
            CHECK(shape(d.file, kUserData) == c.shape);
            CHECK(holds(d.file, new_text));
            CHECK(holds(d.file, new_titl));
        }
}

TEST_CASE("mp4 layout: several new things in one save share their boxes", "[mp4-write][layout]") {   // S19
    const Bytes ilst = file_case("no_udta/text").ilst, text = cbox("nam", 20), titl = asset("titl", 12), id32 = box("ID32", Bytes(20, std::byte{0x49}));
    const std::string n = std::to_string(ilst.size());
    const Mp4Rewrite list{{{}, Mp4New::MovieIlst}, ilst}, user{{{}, Mp4New::MovieUserData}, text}, assets{{{}, Mp4New::MovieUserData}, titl},
        meta{{{}, Mp4New::MovieMeta, mp4_type("ID32")}, id32};
    {   // no `udta`: one is made, with one `free`, inside the innermost box
        const Bytes b = input("no_udta");
        const Done d = lay_out(b, {meta, list, user, assets}, config_of(64, 1 << 20));
        INFO(d.message);
        REQUIRE(d.status == AG4_OK);
        CHECK(shape(d.file, "moov").starts_with("mvhd:108 trak:389 meta:73 udta:"));
        CHECK(shape(d.file, kUserData).starts_with("cnam:28 titl:20 meta:"));
        CHECK(shape(d.file, "moov/udta/meta") == "hdlr:33 ilst:" + n + " free:72");
        CHECK(shape(d.file, "moov/meta") == "hdlr:33 ID32:28");
        CHECK(holds(d.file, box("hdlr", xb::cat({xb::zeros(8), xb::text("ID32"), xb::zeros(13)}))));
        CHECK(shape(lay_out(b, {user}, config_of(64, 1 << 20)).file, kUserData) == "cnam:28 free:72");
        CHECK(shape(lay_out(b, {meta}, config_of(64, 1 << 20)).file, "moov/meta") == "hdlr:33 ID32:28 free:72");
    }
    {   // the boxes behind `moov` take all of it in place
        const Bytes b = input("no_udta_room_behind");
        const Done d = lay_out(b, {list, user, meta}, config_of(64, 1 << 20));
        CHECK(d.mode() == "in-place");
        CHECK(d.file.size() == b.size());
        CHECK(shape(d.file, "moov/udta/meta").starts_with("hdlr:33 ilst:" + n + " free:"));
    }
    {   // user data alone take the `free` that ends the `udta`; the zeros stay last
        const Bytes b = movie_with(box("udta", xb::cat({box("chpl", xb::zeros(9)), room_box(30), room_box(20), xb::zeros(4)})));
        const Done d = lay_out(b, {user, assets}, config_of(64, 1 << 20));
        CHECK(d.mode() == "rebuild");   // 48 bytes into 50
        const Done one = lay_out(b, {user}, config_of(64, 1 << 20));
        CHECK(one.mode() == "in-place");
        CHECK(shape(one.file, kUserData).starts_with("chpl:17 cnam:28 free:22"));
        // a change of the run in front takes the same room first
        const Bytes both = movie_with(box("udta", xb::cat({text, room_box(60)})));
        const Done two = lay_out(both, {over(both, text, cbox("nam", 40)), assets}, config_of(0, 1 << 20));
        CHECK(two.mode() == "rebuild");
        CHECK(shape(two.file, kUserData) == "cnam:48 free:40 titl:20");
    }
}

TEST_CASE("mp4 layout: new metadata in the meta of moov", "[mp4-write][layout]") {   // S32, S34
    const Bytes keys = xb::full_box("keys", 0, 0, xb::cat({xb::u32(1), xb::u32(12), xb::text("mdtaabcd")})), ilst = box("ilst", box("\0\0\0\1", Bytes(20, std::byte{0x44})));
    const Bytes content = xb::cat({keys, box("ilst", Bytes(28, std::byte{0x44}))});
    const Mp4Rewrite mdta{{{}, Mp4New::MovieMeta, mp4_type("mdta")}, content}, id32{{{}, Mp4New::MovieMeta, mp4_type("ID32")}, box("ID32", Bytes(20, std::byte{0x49}))};
    {   // the QuickTime form
        const Done d = lay_out(input("no_udta"), {mdta}, config_of(64, 1 << 20));
        REQUIRE(d.status == AG4_OK);
        const size_t meta = box_at(d.file, "meta");
        CHECK(slice(d.file, meta + 8, 33) == box("hdlr", xb::cat({xb::zeros(8), xb::text("mdta"), xb::zeros(13)})));
        CHECK(shape(d.file, "moov/meta") == "hdlr:33 keys:28 ilst:36 free:72");
    }
    const Bytes hdlr = box("hdlr", xb::cat({xb::zeros(8), xb::text("mdta"), xb::zeros(13)}));
    const Bytes no_keys = xb::full_box("keys", 0, 0, xb::u32(0)), none = box("ilst", {}), country = xb::full_box("ctry", 0, 0, xb::u32(0));
    for (const bool turned : {false, true}) {   // S31: the empty boxes of a removed tag; what stands between them stays
        const Bytes b = movie_with(box("meta", xb::cat({hdlr, turned ? none : no_keys, country, turned ? no_keys : none, room_box(100)})));
        const Done d = lay_out(b, {mdta}, config_of(64, 1 << 20));
        INFO(d.message);
        REQUIRE(d.status == AG4_OK);
        CHECK(d.mode() == "in-place");
        CHECK(shape(d.file, "moov/meta") == "hdlr:33 keys:28 ctry:16 ilst:36 free:60");
        CHECK(holds(d.file, country));
    }
    const Bytes bare = movie_with(box("meta", xb::cat({hdlr, country})));
    CHECK(shape(lay_out(bare, {mdta}, config_of(0, 1 << 20)).file, "moov/meta") == "hdlr:33 keys:28 ilst:36 ctry:16");
    const auto refused = [&](const Bytes& b, const Mp4Rewrite& r) {
        const MemorySource src(b);
        std::string why;
        CHECK(status_of([&] { check_new_mp4_boxes(src, {0, b.size()}, {r.place}, {}, config_of(64, 1 << 20)); }, &why) == AG4_UNSUPPORTED);
        CHECK(lay_out(b, {r}, config_of(64, 1 << 20)).status == AG4_UNSUPPORTED);
        return why;
    };
    CHECK(refused(bare, id32).find("another handler ('mdta')") != std::string::npos);
    CHECK(refused(input("qt_mdta"), mdta).find("no tag of the file") != std::string::npos);
    CHECK(shape(lay_out(movie_with(box("meta", xb::cat({hdlr, no_keys}))), {mdta}, config_of(0, 1 << 20)).file, "moov/meta") == "hdlr:33 keys:28 ilst:36");   // `keys` alone name nothing
    CHECK(refused(movie_with(box("meta", xb::zeros(3))), mdta).find("unknown form") != std::string::npos);
}

TEST_CASE("mp4 layout: a run in a track takes the room behind the movie only if the track ends it", "[mp4-write][layout]") {
    const Bytes text = cbox("nam", 20);
    const Bytes plain = movie_with({}, room_box(200));
    for (const bool ends : {true, false}) {
        INFO(ends);
        Bytes b = with_child(plain, {box_at(plain, "moov"), box_at(plain, "trak")}, box("udta", text));
        if (!ends) b = with_child(b, {box_at(b, "moov")}, box("udta", {}));
        for (size_t i = 0; i < 3; ++i) put32(b, box_at(b, "stco") + 16 + 4 * i, get32(b, box_at(b, "stco") + 16 + 4 * i) + static_cast<uint32_t>(b.size() - plain.size()));
        const Done d = lay_out(b, {over(b, text, cbox("nam", 60))}, config_of(8, 1 << 20));
        REQUIRE(d.status == AG4_OK);
        CHECK(d.mode() == (ends ? "in-place" : "rebuild"));
        CHECK(shape(d.file, "moov/trak/udta") == (ends ? "cnam:68 free:160" : "cnam:68 free:16"));
    }
}

// ---- step 8c: the fragments

namespace {

Bytes be(uint64_t v, unsigned width) {
    Bytes b(width);
    for (unsigned i = 0; i < width; ++i) b[i] = static_cast<std::byte>(v >> (8 * (width - 1 - i)) & 0xFF);
    return b;
}
struct TestRun {
    int64_t data_offset;
    uint32_t samples, size;
};
// A `moof` with one `traf` of the track 1 and an explicit base.
Bytes moof_of(uint64_t base, const std::vector<TestRun>& runs) {
    Bytes traf = box("tfhd", xb::cat({be(1, 4), be(1, 4), be(base, 8)}));
    for (const TestRun& r : runs) {
        Bytes sizes;
        for (uint32_t i = 0; i < r.samples; ++i) sizes = xb::cat({sizes, be(r.size, 4)});
        traf = xb::cat({traf, box("trun", xb::cat({be(0x201, 4), be(r.samples, 4), be(static_cast<uint32_t>(static_cast<int32_t>(r.data_offset)), 4), sizes}))});
    }
    return box("moof", xb::cat({box("mfhd", xb::cat({be(0, 4), be(1, 4)})), box("traf", traf)}));
}

// `head`, zero bytes and `tail`.
class GapSource final : public ByteSource {
public:
    GapSource(Bytes head, uint64_t zeros, Bytes tail) : head_(std::move(head)), tail_(std::move(tail)), zeros_(zeros) {}
    uint64_t size() const override { return head_.size() + zeros_ + tail_.size(); }
    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
        if (offset >= size()) return 0;
        const size_t n = static_cast<size_t>(std::min<uint64_t>(dst.size(), size() - offset));
        for (size_t i = 0; i < n; ++i) {
            const uint64_t at = offset + i;
            dst[i] = at < head_.size() ? head_[static_cast<size_t>(at)] : at < head_.size() + zeros_ ? std::byte{0} : tail_[static_cast<size_t>(at - head_.size() - zeros_)];
        }
        return n;
    }

private:
    Bytes head_, tail_;
    uint64_t zeros_;
};

}  // namespace

TEST_CASE("mp4 layout: a room in which a run of a fragment lies is no room", "[mp4-write][layout][fragments]") {
    // the `free` behind the movie holds the samples of a fragment, at its start or somewhere inside
    const Bytes plain = input("fragmented_noroom");
    const size_t behind = box_at(plain, "moov") + get32(plain, box_at(plain, "moov"));
    const Bytes room = box("free", Bytes(3000, std::byte{0x5A}));
    for (const uint64_t inside : {uint64_t{0}, uint64_t{2000}, uint64_t{4000}}) {   // the last one: in the `mdat`, and the room is free
        INFO(inside);
        Bytes b = xb::cat({Bytes(plain.begin(), plain.begin() + static_cast<std::ptrdiff_t>(behind)), room, Bytes(plain.begin() + static_cast<std::ptrdiff_t>(behind), plain.end())});
        for (size_t i = 0; i < 3; ++i) put32(b, box_at(b, "stco") + 16 + 4 * i, get32(b, box_at(b, "stco") + 16 + 4 * i) + static_cast<uint32_t>(room.size()));
        const size_t mdat = box_at(b, "mdat");
        const Bytes moof = moof_of(inside == 4000 ? mdat + 8 : behind + 8 + inside, {{0, 2, 10}});
        b = xb::cat({b, moof});
        const Done d = lay_out(b, {rewrite(b, kMovieList, file_case("fragmented_noroom/text").ilst)}, config_of(0, 1 << 20));
        INFO(d.message);
        REQUIRE(d.status == AG4_OK);
        CHECK(d.mode() == (inside == 4000 ? "in-place" : "rebuild"));
        if (inside == 4000) continue;
        const uint64_t grown = d.file.size() - b.size();
        CHECK(get32(d.file, box_at(d.file, "tfhd") + 20) == behind + 8 + inside + grown);
    }
}

TEST_CASE("mp4 layout: runs in front of the movie and behind it, and a base of 0", "[mp4-write][layout][fragments]") {
    const Bytes plain = input("behind_mdat");   // mdat, then moov
    const size_t front = box_at(plain, "mdat") + 8;
    const Bytes sound = box("mdat", Bytes(40, std::byte{0x33}));
    const size_t behind = plain.size() + moof_of(0, {{0, 2, 10}, {0, 2, 20}}).size() + 8;
    const Bytes list = file_case("behind_mdat/text").ilst;
    for (const uint64_t base : {uint64_t{0}, uint64_t{front}, uint64_t{plain.size()}}) {
        INFO(base);
        const auto off = [&](size_t at) { return static_cast<int64_t>(at) - static_cast<int64_t>(base); };
        const Bytes b = xb::cat({plain, moof_of(base, {{off(front), 2, 10}, {off(behind), 2, 20}}), sound});
        const Done d = lay_out(b, {rewrite(b, kMovieList, list)}, config_of(64, 1 << 20));
        INFO(d.message);
        REQUIRE(d.status == AG4_OK);
        const uint32_t grown = static_cast<uint32_t>(d.file.size() - b.size());
        REQUIRE(grown > 0);
        const uint32_t now = get32(d.file, box_at(d.file, "tfhd") + 20);
        CHECK(now + get32(d.file, box_at(d.file, "trun", 0) + 16) == front);
        CHECK(now + get32(d.file, box_at(d.file, "trun", 1) + 16) == behind + grown);
        CHECK(d.file.at(behind + grown) == std::byte{0x33});
    }
    // a tag in front goes: the base cannot get smaller than 0, so the offsets take the way
    const Bytes tag(200, std::byte{0x11});
    Bytes b = xb::cat({tag, plain, moof_of(0, {{static_cast<int64_t>(front + tag.size()), 2, 10}})});
    for (size_t i = 0; i < 3; ++i) put32(b, box_at(b, "stco") + 16 + 4 * i, get32(b, box_at(b, "stco") + 16 + 4 * i) + 200);
    Mp4Around around;
    around.boxes = {tag.size(), b.size() - tag.size()};
    around.front.push_back(removed_step({0, tag.size()}, RangeKind::Tag, "a test"));
    WritePlan plan;
    plan.old_size = b.size();
    lay_out_mp4(plan, MemorySource(b), {}, around, config_of(64, 1 << 20));
    const Bytes now = apply_plan(plan, b);
    CHECK(now.size() == b.size() - tag.size());
    CHECK(get32(now, box_at(now, "tfhd") + 16) == 0);
    CHECK(get32(now, box_at(now, "tfhd") + 20) == 0);
    CHECK(get32(now, box_at(now, "trun") + 16) == front);
}

TEST_CASE("mp4 layout: an index of 32 bits gets wide when a fragment passes 4 GiB", "[mp4-write][layout][fragments]") {
    const Bytes plain = input("front_noroom");
    const uint64_t moof_at = 0xFFFFFFFF - 50, head = plain.size() + 8;
    const Bytes start = xb::cat({plain, be(moof_at - plain.size(), 4), be(fourcc("mdat"), 4)});
    const Bytes moof = moof_of(plain.size() + 8, {{0, 2, 10}});
    const auto mfra = [&](uint64_t size, uint64_t mfro) {
        const Bytes tfra = box("tfra", xb::cat({be(0, 4), be(1, 4), be(0, 4), be(2, 4), be(7, 4), be(moof_at, 4), be(0x010101, 3), be(9, 4), be(12, 4), be(0x010102, 3)}));
        Bytes b = box("mfra", xb::cat({tfra, box("mfro", xb::cat({be(0, 4), be(mfro, 4)}))}));
        CHECK(b.size() == size);
        return b;
    };
    const GapSource src(start, moof_at - head, xb::cat({moof, mfra(70, 70)}));
    WritePlan plan;
    plan.old_size = src.size();
    const std::optional<ByteRange> list = find_path(src, kMovieList);
    REQUIRE(list);
    lay_out_mp4(plan, src, {Mp4Rewrite{{*list}, file_case("front_noroom/text").ilst}}, {}, config_of(64, 1 << 20));
    verify_mp4_positions(plan, src, Limits());
    const uint64_t moved = plan.new_size() - src.size() - 16;   // two entries, each 8 bytes longer
    const Step& index = plan.steps.back();
    REQUIRE(index.kind == StepKind::Emit);
    const Bytes tfra = box("tfra", xb::cat({be(1ULL << 24, 4), be(1, 4), be(0, 4), be(2, 4), be(7, 8), be(moof_at + moved, 8), be(0x010101, 3), be(9, 8), be(12, 8), be(0x010102, 3)}));
    CHECK((index.bytes == box("mfra", xb::cat({tfra, box("mfro", xb::cat({be(0, 4), be(86, 4)}))}))));
    CHECK(std::any_of(plan.infos.begin(), plan.infos.end(), [](const std::string& s) { return s.find("was wrong before") != std::string::npos; }));   // the second entry
}

TEST_CASE("mp4 layout: a tag behind the fragments that one of them names", "[mp4-write][layout][fragments]") {   // the review of 2026-12-26
    const Bytes plain = input("front_noroom");
    const Bytes tag = xb::cat({be(0x544147, 3), Bytes(125)});   // "TAG"
    const size_t moof = moof_of(0, {}).size();
    Mp4Around around;
    around.boxes = {0, plain.size() + moof};

    // a base without samples at the end of the boxes, where the tag begins: it names nothing, and no position follows a tag
    const Bytes idle = xb::cat({plain, moof_of(plain.size() + moof, {}), tag});
    around.back = {copy_step({plain.size() + moof, 128}, RangeKind::Tag)};
    const Done d = lay_out(idle, {rewrite(idle, kMovieList, file_case("front_noroom/text").ilst)}, config_of(64, 1 << 20), around);
    INFO(d.message);
    REQUIRE(d.status == AG4_OK);
    CHECK(d.file.size() > idle.size());
    CHECK(get32(d.file, box_at(d.file, "tfhd") + 20) == plain.size() + moof);

    // a `moof` that cannot be read whole, with a run that can: its samples reach into the tag that this save replaces
    const Bytes whole = moof_of(0, {{static_cast<int64_t>(plain.size()), 2, 100}});
    Bytes damaged = xb::cat({whole, be(fourcc("junk"), 4)});
    put32(damaged, 0, static_cast<uint32_t>(damaged.size()));
    const Bytes b = xb::cat({plain, damaged, tag});
    around.boxes.length = plain.size() + damaged.size();
    around.back = {emit_step({around.boxes.length, 128}, RangeKind::Tag, Bytes(128, std::byte{1}))};
    CHECK(lay_out(b, {}, config_of(64, 1 << 20), around).status == AG4_UNSUPPORTED);
}

TEST_CASE("mp4 layout: two tracks of one ID, one of them with its data in another file", "[mp4-write][layout][fragments]") {   // the review of 2026-12-26
    const auto it = std::find_if(mv::vectors_8c().files.begin(), mv::vectors_8c().files.end(), [](const mv::FileCase8b& c) { return c.name == "external_explicit/grow"; });
    REQUIRE(it != mv::vectors_8c().files.end());
    Bytes b = mv::vectors_8c().inputs.at(it->input);
    const std::vector<Mp4Rewrite> rewrites = {rewrite_8b(it->rewrites.at(0))};
    CHECK(lay_out(b, rewrites, config_of(64, 1 << 20)).status == AG4_OK);
    put32(b, box_at(b, "tkhd", 1) + 20, 1);
    CHECK(lay_out(b, rewrites, config_of(64, 1 << 20)).status == AG4_UNSUPPORTED);   // nobody can say of which one the runs are
}

TEST_CASE("mp4 layout: many runs, rooms and references take time in proportion", "[mp4-write][layout][fragments]") {   // the review of 2026-12-26: quadratic
    const Bytes plain = input("front_noroom");
    const Bytes& list = file_case("front_noroom/text").ilst;
    const auto rooms = [&](uint32_t n) {   // every run covers every room
        Bytes b = plain;
        for (uint32_t i = 0; i < n; ++i) xb::append(b, box("free", {}));
        xb::append(b, moof_of(plain.size(), std::vector<TestRun>(n, TestRun{0, 1, 8 * n})));
        return b;
    };
    const auto references = [&](uint32_t n) {
        Bytes index = xb::cat({be(0, 4), be(1, 4), be(1000, 4), be(0, 4), be(0, 4), be(0, 2), be(20 * n, 2)}), fragments;
        for (uint32_t i = 0; i < 20 * n; ++i) xb::append(index, xb::cat({be(1, 4), be(1, 4), be(0, 4)}));
        for (uint32_t i = 0; i < n; ++i) xb::append(fragments, moof_of(plain.size() - 4, {{0, 1, 4}}));   // the end of the last `mdat`: every base moves
        return xb::cat({plain, box("sidx", index), fragments});
    };
    // Four times as much takes four times as long, or sixteen times when the work is quadratic; a limit in seconds would depend on the machine and the build.
    const auto grows = [&](const auto& make, uint32_t n) {
        const Bytes one = make(n), four = make(4 * n);
        const auto best = [&](const Bytes& b, double least) {
            for (int k = 0; k < 3; ++k) {
                const auto start = std::chrono::steady_clock::now();
                const ag4_status status = lay_out(b, {rewrite(b, kMovieList, list)}, config_of(64, 1 << 20)).status;
                least = std::min(least, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
                if (status != AG4_OK) FAIL("the plan is refused");
            }
            return least;
        };
        // milliseconds, which another process on the machine disturbs: measured again before it counts as too much; quadratic work stays at sixteen times
        double small = best(one, 1e9), large = best(four, 1e9);
        for (int again = 0; again < 10 && large >= 9 * small; ++again) large = best(four, large);
        INFO(small << " s and " << large << " s");
        CHECK(large < 9 * small);
    };
    grows(rooms, 2000);
    grows(references, 750);

    // of a `sidx` only what its fields can name is read
    const Bytes b = xb::cat({plain, box("sidx", xb::cat({Bytes(30), be(0, 2), Bytes(size_t{16} << 20)}))});
    const Counted src(b);
    WritePlan plan;
    plan.old_size = b.size();
    lay_out_mp4(plan, src, {rewrite(b, kMovieList, list)}, {}, config_of(64, 1 << 20));
    CHECK(src.read() < 2 << 20);
}

TEST_CASE("mp4 layout: a wrong and a forgotten position of a fragment are found", "[mp4-write][layout][fragments]") {
    size_t planted = 0;
    const auto found = [&](const WritePlan& plan, const Bytes& b) {
        std::string wrong;
        const ag4_status s = status_of([&] { verify_mp4_positions(plan, MemorySource(b), Limits()); }, &wrong);
        INFO(wrong);
        CHECK(s == AG4_INTERNAL);
        ++planted;
    };
    for (const mv::FileCase8b& c : mv::vectors_8c().files) {
        if (c.rewrites.empty() || c.result != "rebuild") continue;
        INFO(c.name);
        const Bytes& b = mv::vectors_8c().inputs.at(c.input);
        std::vector<Mp4Rewrite> rewrites;
        for (const mv::Rewrite8b& r : c.rewrites) rewrites.push_back(rewrite_8b(r));
        const Done d = lay_out(b, rewrites, config_of(std::min(c.padding, c.max_padding), c.max_padding));
        REQUIRE(d.status == AG4_OK);
        Budget budget{Limits()};
        const Mp4Walk walk = walk_boxes(MemorySource(b), {0, b.size()}, 0, 0, Limits(), budget);
        const auto in_fragments = [&](uint64_t at) {
            return std::any_of(walk.boxes.begin(), walk.boxes.end(), [&](const Mp4Box& k) {
                return (k.type == mp4_type("moof") || k.type == mp4_type("sidx") || k.type == mp4_type("mfra")) && k.range.offset <= at && at < k.range.end();
            });
        };
        for (size_t i = 0; i < d.plan.steps.size(); ++i) {
            const Step& s = d.plan.steps[i];
            if (s.kind != StepKind::Emit || s.bytes.empty() || s.source.length == 0 || !in_fragments(s.source.offset)) continue;
            INFO("the step " << i << " at " << s.source.offset);
            WritePlan wrong = d.plan;
            wrong.steps[i].bytes.back() ^= std::byte{1};
            found(wrong, b);
            if (s.bytes.size() != s.source.length) continue;
            WritePlan forgotten = d.plan;
            forgotten.steps[i].bytes = slice(b, s.source.offset, static_cast<size_t>(s.source.length));
            if (forgotten.steps[i].bytes != s.bytes) found(forgotten, b);
        }
    }
    WARN("  " << planted << " faults planted");
    CHECK(planted > 100);
}
