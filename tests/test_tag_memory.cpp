// SPDX-License-Identifier: LGPL-2.1-or-later
// The memory of the tags (plan 2026-10-23-memory-peak, Tasks 3 and 4): read_tag and the readers of the containers hold the raw bytes of a tag
// on budget.memory before they read them, the codecs charge every text with its UTF-8 size before they allocate it, the holds end with their
// buffers, and tag_memory counts the strings that the codecs charged only once.  Task 3: APE, ID3v1, Lyrics3, ID3v2; Task 4 (the end of this
// file): FLAC, RIFF/AIFF, ASF and MP4.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "formats/aiff_reader.hpp"
#include "formats/asf_reader.hpp"
#include "formats/container_tags.hpp"
#include "formats/flac_reader.hpp"
#include "formats/mp4_reader.hpp"
#include "formats/wav_reader.hpp"
#include "io/source.hpp"
#include "support/ape_builder.hpp"
#include "support/asf_builder.hpp"
#include "support/flac_builder.hpp"
#include "support/id3v2_builder.hpp"
#include "support/mp4_builder.hpp"
#include "support/riff_builder.hpp"
#include "tags/flac_picture.hpp"
#include "tags/id3v2.hpp"
#include "tags/vorbis_comment.hpp"

#include <algorithm>
#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

using namespace ag4;
namespace apeb = testsupport::apeb;
namespace ib = id3v2_builder;
namespace asfb = testsupport::asfb;
namespace fb = testsupport::flacb;
namespace m4 = testsupport::mp4b;
namespace rb = testsupport::riffb;
using Bytes = std::vector<std::byte>;

namespace {

// A source over memory that records the largest single read: for the claims "refused before the raw bytes are read".
class RecordingSource final : public ByteSource {
public:
    explicit RecordingSource(const Bytes& bytes) : inner_(bytes) {}
    uint64_t size() const override { return inner_.size(); }
    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
        largest_ = std::max<size_t>(largest_, dst.size());
        return inner_.read_at(offset, dst);
    }
    size_t largest_read() const { return largest_; }

private:
    MemorySource inner_;
    mutable size_t largest_ = 0;
};

Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes r;
    for (const Bytes& p : parts) r.insert(r.end(), p.begin(), p.end());
    return r;
}

Bytes ape_tag(const std::string& value) {
    apeb::Spec s;
    s.ape_items = {{"Title", value}};
    uint64_t total = 0;
    return apeb::detail::ape_tag_bytes(s, total);
}

// An ID3v2.3 tag with one TXXX frame: encoding 0, an empty description, the value.
Bytes id3v2_txxx(const std::string& value, uint8_t tag_flags = 0) {
    Bytes data = ib::b({0, 0});
    ib::put(data, ib::text(value));
    return ib::tag_bytes(3, tag_flags, ib::frame("TXXX", data, 0, 3));
}

ReaderOptions options_with(uint64_t memory_limit) {
    ReaderOptions o;
    o.limits.max_memory_per_handle = memory_limit;
    return o;
}

std::optional<TagRead> read_tag_of(const ByteSource& src, TagKind kind, uint64_t length, const ReaderOptions& o, Budget& budget) {
    Diagnostics diagnostics;
    return read_tag(src, TagExtent{kind, {0, length}}, TagPosition::Start, o, budget, diagnostics);
}

constexpr size_t kN = 4000;

}  // namespace

TEST_CASE("read_tag: the raw bytes of an APE tag are held before they are read") {
    const Bytes tag = ape_tag(std::string(kN, 'a'));
    const RecordingSource src(tag);
    const ReaderOptions o = options_with(2000);   // the tag is larger than that
    Budget budget(o.limits);
    CHECK_THROWS_MATCHES(read_tag_of(src, TagKind::Ape, tag.size(), o, budget), Failure,
                         Catch::Matchers::Predicate<Failure>([](const Failure& f) { return f.status() == AG4_LIMIT_EXCEEDED; }));
    CHECK(src.largest_read() == 0);   // refused before the read: nothing was decoded
    CHECK(budget.memory.used() == 0);
}

TEST_CASE("read_tag: the raw bytes of an ID3v2 tag with unsynchronisation, and of a frame, are held before they are read") {
    const ReaderOptions o = options_with(2000);
    for (const uint8_t flags : {uint8_t{0x80}, uint8_t{0}}) {   // the whole tag resynchronised; a frame read as its decoder needs it
        const Bytes tag = id3v2_txxx(std::string(kN, 'a'), flags);
        const RecordingSource src(tag);
        Budget budget(o.limits);
        CHECK_THROWS_MATCHES(read_tag_of(src, TagKind::Id3v2, tag.size(), o, budget), Failure,
                             Catch::Matchers::Predicate<Failure>([](const Failure& f) { return f.status() == AG4_LIMIT_EXCEEDED; }));
        CHECK(src.largest_read() < 64);   // the headers only: not the 4,000 bytes
        CHECK(budget.memory.used() == 0);
    }
}

TEST_CASE("parse_id3v2: the resynchronised copy of the tag is held with the raw tag") {
    // a tag of 3,000 zero bytes (padding: no frames) with whole-tag unsynchronisation: raw 3,000 bytes and a copy of 3,000 bytes
    const Bytes tag = ib::tag_bytes(3, 0x80, Bytes(3000, std::byte{0}));
    const MemorySource src(tag);
    for (const uint64_t limit : {uint64_t{3000}, uint64_t{5999}}) {   // the raw tag fits, the copy does not
        Limits limits;
        limits.max_memory_per_handle = limit;
        Budget budget(limits);
        Diagnostics diagnostics;
        CHECK_THROWS_MATCHES(parse_id3v2(src, 0, tag.size(), limits, budget, diagnostics), Failure,
                             Catch::Matchers::Predicate<Failure>([](const Failure& f) { return f.status() == AG4_LIMIT_EXCEEDED; }));
        CHECK(budget.memory.used() == 0);
    }
    Limits limits;
    limits.max_memory_per_handle = 6000;
    Budget budget(limits);
    Diagnostics diagnostics;
    const Id3v2Tag parsed = parse_id3v2(src, 0, tag.size(), limits, budget, diagnostics);
    CHECK(parsed.whole_tag_unsynchronised);
    CHECK(budget.memory.used() == 0);   // both holds ended with the buffers
}

TEST_CASE("read_tag: the data of the frames of a tag with unsynchronisation are held in the parsed frames and in the decoder") {
    // two TXXX frames of kN bytes: at the text of the second frame the parsed frames (2 kN), the first text (kN), the value of the second frame
    // (kN) and its text (kN) are there together, which is more than the resynchronisation needs (the raw tag and its copy, 4 kN)
    Bytes data = ib::b({0, 0});
    ib::put(data, Bytes(kN, std::byte{'a'}));
    Bytes body = ib::frame("TXXX", data, 0, 3);
    ib::put(body, ib::frame("TXXX", data, 0, 3));
    const Bytes tag = ib::tag_bytes(3, 0x80, body);
    const MemorySource src(tag);
    {
        const ReaderOptions o = options_with(4 * kN + 500);
        Budget budget(o.limits);
        CHECK_THROWS_MATCHES(read_tag_of(src, TagKind::Id3v2, tag.size(), o, budget), Failure,
                             Catch::Matchers::Predicate<Failure>([](const Failure& f) { return f.status() == AG4_LIMIT_EXCEEDED; }));
    }
    {
        const ReaderOptions o = options_with(5 * kN + 500);
        Budget budget(o.limits);
        REQUIRE(read_tag_of(src, TagKind::Id3v2, tag.size(), o, budget));
        CHECK(budget.memory.used() == 2 * (4 + kN));   // "TXXX" and the text of each frame
    }
}

TEST_CASE("read_tag: the resynchronised copy of a frame with unsynchronisation is held with the frame") {
    // a v2.4 PRIV frame with the unsynchronisation flag (no text is made): the frame (kN bytes) and its resynchronised copy at the same time
    Bytes data = ib::b({'A', 0});
    ib::put(data, Bytes(kN, std::byte{'x'}));
    const Bytes tag = ib::tag_bytes(4, 0, ib::frame("PRIV", data, 0x0002, 4));
    const MemorySource src(tag);
    {
        const ReaderOptions o = options_with(kN + 100);   // the frame fits, the copy does not
        Budget budget(o.limits);
        CHECK_THROWS_MATCHES(read_tag_of(src, TagKind::Id3v2, tag.size(), o, budget), Failure,
                             Catch::Matchers::Predicate<Failure>([](const Failure& f) { return f.status() == AG4_LIMIT_EXCEEDED; }));
        CHECK(budget.memory.used() == 0);
    }
    {
        const ReaderOptions o = options_with(2 * kN + 100);
        Budget budget(o.limits);
        REQUIRE(read_tag_of(src, TagKind::Id3v2, tag.size(), o, budget));
        CHECK(budget.memory.used() == 4 + 1);   // "PRIV" and the owner "A"
    }
}

// An APE v2 tag without a header with one binary item "Cover Art (Front)": the description, a zero byte, three bytes of image.
Bytes ape_cover(const std::string& description) {
    const std::string key = "Cover Art (Front)";
    Bytes value;
    for (const char c : description) value.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    value.push_back(std::byte{0});
    for (const char c : std::string("img")) value.push_back(static_cast<std::byte>(c));
    auto le32 = [](Bytes& b, uint32_t v) {
        for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
    };
    Bytes items;
    le32(items, static_cast<uint32_t>(value.size()));
    le32(items, 2);   // binary
    for (const char c : key) items.push_back(static_cast<std::byte>(c));
    items.push_back(std::byte{0});
    items.insert(items.end(), value.begin(), value.end());
    Bytes tag = items;
    for (const char c : std::string("APETAGEX")) tag.push_back(static_cast<std::byte>(c));
    le32(tag, 2000);
    le32(tag, static_cast<uint32_t>(items.size() + 32));
    le32(tag, 1);
    le32(tag, 0);
    for (int i = 0; i < 8; ++i) tag.push_back(std::byte{0});
    return tag;
}

TEST_CASE("read_tag: the description of an APE picture is charged before it is allocated") {
    for (const bool ascii : {true, false}) {
        const Bytes tag = ape_cover(std::string(kN, ascii ? 'a' : '\xE9'));
        const MemorySource src(tag);
        const ReaderOptions o = options_with(tag.size() + 17 + kN);   // the tag, the key (17), and kN bytes for the description
        Budget budget(o.limits);
        if (ascii) {
            const std::optional<TagRead> r = read_tag_of(src, TagKind::Ape, tag.size(), o, budget);
            REQUIRE(r);
            CHECK(r->pictures.at(0).description.size() == kN);
        } else {
            CHECK_THROWS_MATCHES(read_tag_of(src, TagKind::Ape, tag.size(), o, budget), Failure,
                                 Catch::Matchers::Predicate<Failure>([](const Failure& f) { return f.status() == AG4_LIMIT_EXCEEDED; }));
        }
    }
}

TEST_CASE("read_tag: an APE text whose UTF-8 size does not fit is refused before it is allocated") {
    // the tag is held (its size), the key "Title" is charged (5), and the text of kN bytes needs kN more: the limit allows 'a' (kN bytes) and
    // not 0xE9 (two bytes or more each)
    for (const bool ascii : {true, false}) {
        const Bytes tag = ape_tag(std::string(kN, ascii ? 'a' : '\xE9'));
        const RecordingSource src(tag);
        const ReaderOptions o = options_with(tag.size() + 5 + kN);
        Budget budget(o.limits);
        if (ascii) {
            const std::optional<TagRead> r = read_tag_of(src, TagKind::Ape, tag.size(), o, budget);
            REQUIRE(r);
            CHECK(r->tag.items.at(0).texts.at(0).size() == kN);
        } else {
            CHECK_THROWS_MATCHES(read_tag_of(src, TagKind::Ape, tag.size(), o, budget), Failure,
                                 Catch::Matchers::Predicate<Failure>([](const Failure& f) { return f.status() == AG4_LIMIT_EXCEEDED; }));
            CHECK(budget.memory.used() == 5);   // the key; the text was not charged and not allocated; the hold of the raw tag ended
        }
    }
}

TEST_CASE("read_tag: an ID3v2 text whose UTF-8 size does not fit is refused before it is allocated") {
    // the frame is held (kN + 2 bytes), the description is empty, the text needs kN more for 'a' and more for 0xE9
    for (const bool ascii : {true, false}) {
        const Bytes tag = id3v2_txxx(std::string(kN, ascii ? 'a' : '\xE9'));
        const MemorySource src(tag);
        const ReaderOptions o = options_with((kN + 2) + kN);
        Budget budget(o.limits);
        if (ascii) {
            const std::optional<TagRead> r = read_tag_of(src, TagKind::Id3v2, tag.size(), o, budget);
            REQUIRE(r);
            CHECK(r->tag.items.at(0).texts.at(0).size() == kN);
        } else {
            CHECK_THROWS_MATCHES(read_tag_of(src, TagKind::Id3v2, tag.size(), o, budget), Failure,
                                 Catch::Matchers::Predicate<Failure>([](const Failure& f) { return f.status() == AG4_LIMIT_EXCEEDED; }));
            CHECK(budget.memory.used() == 0);   // nothing charged: the hold of the frame ended, the text was refused
        }
    }
}

TEST_CASE("read_tag: an inflated frame is held before it is allocated, and the memory limit is no MaxDecompressedPerTag") {
    // a PRIV frame (owner "A", 600 KiB of zero bytes) as a compressed v2.4 frame with a data length indicator
    const size_t runs = 600 * 1024 / 258;
    const Bytes prefix = ib::b({'A'});
    const Bytes tag = ib::tag_bytes(
        4, 0, ib::frame("PRIV", cat({ib::synchsafe(static_cast<uint32_t>(prefix.size() + 1 + runs * 258)), ib::zlib_of_zeros(prefix, runs)}), 0x0009));
    const MemorySource src(tag);
    {   // 300 KiB of memory: the compressed frame (a few bytes) fits, the 600 KiB do not: the analysis fails, the frame does not become opaque
        const ReaderOptions o = options_with(300 * 1024);
        Budget budget(o.limits);
        CHECK_THROWS_MATCHES(read_tag_of(src, TagKind::Id3v2, tag.size(), o, budget), Failure,
                             Catch::Matchers::Predicate<Failure>([](const Failure& f) { return f.status() == AG4_LIMIT_EXCEEDED; }));
        CHECK(budget.memory.used() == 0);
    }
    {   // 1 MiB: read; afterwards only the key "PRIV" and the description "A" are charged (the holds ended)
        const ReaderOptions o = options_with(1024 * 1024);
        Budget budget(o.limits);
        const std::optional<TagRead> r = read_tag_of(src, TagKind::Id3v2, tag.size(), o, budget);
        REQUIRE(r);
        CHECK(r->tag.items.at(0).kind == ItemKind::Binary);
        CHECK(budget.memory.used() == 4 + 1);
    }
}

TEST_CASE("read_tag: the holds end with the buffers, and what stays is the text") {
    SECTION("APE: the key and the text") {
        const Bytes tag = ape_tag(std::string(kN, 'a'));
        const MemorySource src(tag);
        const ReaderOptions o = options_with(1u << 20);
        Budget budget(o.limits);
        REQUIRE(read_tag_of(src, TagKind::Ape, tag.size(), o, budget));
        CHECK(budget.memory.used() == 5 + kN);   // "Title" and the text; the hold of the raw tag (tag.size() bytes) is gone
    }
    SECTION("ID3v2: the frame ID and the text") {
        const Bytes tag = id3v2_txxx(std::string(kN, 'a'));
        const MemorySource src(tag);
        const ReaderOptions o = options_with(1u << 20);
        Budget budget(o.limits);
        REQUIRE(read_tag_of(src, TagKind::Id3v2, tag.size(), o, budget));
        CHECK(budget.memory.used() == 4 + kN);   // "TXXX" and the text
    }
    SECTION("ID3v2 with unsynchronisation of the whole tag: the same") {
        const Bytes tag = id3v2_txxx(std::string(kN, 'a'), 0x80);
        const MemorySource src(tag);
        const ReaderOptions o = options_with(1u << 20);
        Budget budget(o.limits);
        REQUIRE(read_tag_of(src, TagKind::Id3v2, tag.size(), o, budget));
        CHECK(budget.memory.used() == 4 + kN);
    }
    SECTION("ID3v1: the keys and the texts of the fields") {
        Bytes tag(128, std::byte{0});
        const std::string head = "TAGSong";
        for (size_t i = 0; i < head.size(); ++i) tag[i] = static_cast<std::byte>(head[i]);
        tag[127] = std::byte{255};   // no genre
        const MemorySource src(tag);
        const ReaderOptions o = options_with(1u << 20);
        Budget budget(o.limits);
        REQUIRE(read_tag_of(src, TagKind::Id3v1, tag.size(), o, budget));
        CHECK(budget.memory.used() == 5 + 4);   // "TITLE", "Song"
    }
    SECTION("Lyrics3 v1: the key and the text, and the text that does not fit is refused") {
        std::string lyrics = "LYRICSBEGIN" + std::string(kN, '\xE9') + "LYRICSEND";
        Bytes tag;
        for (const char c : lyrics) tag.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
        const MemorySource src(tag);
        const ReaderOptions tight = options_with(tag.size() + 3 + kN);   // the text needs more than kN bytes as UTF-8
        Budget tight_budget(tight.limits);
        CHECK_THROWS_MATCHES(read_tag_of(src, TagKind::Lyrics3v1, tag.size(), tight, tight_budget), Failure,
                             Catch::Matchers::Predicate<Failure>([](const Failure& f) { return f.status() == AG4_LIMIT_EXCEEDED; }));
        const ReaderOptions roomy = options_with(1u << 20);
        Budget budget(roomy.limits);
        REQUIRE(read_tag_of(src, TagKind::Lyrics3v1, tag.size(), roomy, budget));
        CHECK(budget.memory.used() >= 3 + 2 * kN);   // the key and the text (two bytes or more per byte), not the raw tag
        CHECK(budget.memory.used() < 3 + 2 * kN + 100);
    }
}

TEST_CASE("tag_memory: the strings that the codec charged are not counted again") {
    const Bytes tag = ape_tag(std::string(kN, 'a'));
    const MemorySource src(tag);
    const ReaderOptions o = options_with(1u << 20);
    Budget budget(o.limits);
    std::optional<TagRead> r = read_tag_of(src, TagKind::Ape, tag.size(), o, budget);
    REQUIRE(r);
    const uint64_t structure = memory_bytes<TagInstance>() + memory_bytes<Item>() + memory_bytes<std::string>();
    CHECK(tag_memory(*r) == structure);   // the key and the text are charged by the codec, not counted by tag_memory
}

// ---------------------------------------------------------------------------------------------------------------------------------------
// Task 4: FLAC, RIFF/AIFF, ASF, MP4.  The whole-file readers are called with a RecordingSource; a tag value of kBig bytes in a small file whose
// reader needs well below kRoom bytes for everything else.
// ---------------------------------------------------------------------------------------------------------------------------------------

namespace {

constexpr size_t kBig = 40000;      // the value of a tag
constexpr uint64_t kRoom = 20000;   // what a reader needs for the rest of a small file (layout, the model)

using Reader = FileModel (*)(const ByteSource&, const ReaderOptions&);

struct Outcome {
    int status = 0;
    size_t largest_read = 0;
};

Outcome run(Reader reader, const Bytes& file, uint64_t memory_limit) {
    const RecordingSource src(file);
    Outcome o;
    try {
        (void)reader(src, options_with(memory_limit));
    } catch (const Failure& f) {
        o.status = f.status();
    }
    o.largest_read = src.largest_read();
    return o;
}

constexpr int kLimit = AG4_LIMIT_EXCEEDED;

Bytes flac_with(const std::vector<fb::Block>& blocks) { return fb::stream_of(fb::audio(fb::StreamSpec{}), blocks); }

Bytes flac_vorbis(const std::string& value) { return flac_with({fb::vorbis_comment("ag4", {"TITLE=" + value})}); }

Bytes flac_picture(size_t n) { return flac_with({fb::picture(3, "image/png", "", 1, 1, 24, 0, Bytes(n, std::byte{0x89}))}); }

Bytes wav_with(const std::vector<rb::Chunk>& chunks) {
    std::vector<rb::Chunk> all{rb::fmt_pcm(2, 44100, 16), rb::data(rb::pcm_payload(100, 2, 16))};
    all.insert(all.end(), chunks.begin(), chunks.end());
    return rb::file(rb::Form::Riff, all);
}

Bytes aiff_with(const std::vector<rb::Chunk>& chunks) {
    std::vector<rb::Chunk> all{rb::comm(2, 100, 16, 44100), rb::ssnd(rb::pcm_payload(100, 2, 16, true, true))};
    all.insert(all.end(), chunks.begin(), chunks.end());
    return rb::file(rb::Form::Aiff, all);
}

Bytes mp4_with(const std::vector<m4::Part>& items) {
    m4::MovieSpec spec;
    spec.tracks = {m4::tracks::pcm(m4::tracks::Pcm{})};
    spec.moov_extra = m4::udta({m4::itunes_meta(items)});
    return m4::file_of(spec).bytes;
}

Bytes wma_with(const std::vector<asfb::Attr>& extended, const std::vector<asfb::Attr>& metadata) {
    asfb::FileSpec spec;
    spec.extended = extended;
    spec.metadata = metadata;
    return asfb::build(spec).bytes;
}

std::string wide_value(size_t utf16_bytes, bool e_acute) {
    std::string s;
    for (size_t i = 0; i < utf16_bytes / 2; ++i) s += e_acute ? "\xC3\xA9" : "a";
    return s;
}

}  // namespace

TEST_CASE("flac: the raw bytes of a block are held before they are read") {
    const Bytes vorbis = flac_vorbis(std::string(kBig, 'a'));
    const Bytes picture = flac_picture(kBig);
    for (const Bytes* file : {&vorbis, &picture}) {
        const Outcome o = run(read_flac, *file, kBig / 2);   // the block alone is larger than that
        CHECK(o.status == kLimit);
        CHECK(o.largest_read < kBig);   // refused before the read: the value was not read (the scans read 32 KiB at most)
    }
}

TEST_CASE("flac: a Vorbis text whose UTF-8 size does not fit is refused, one that fits is read") {
    // the block is held (kBig + the header), the text needs kBig more for 'a' and 2 kBig for 0xE9 (Windows-1252)
    const uint64_t limit = 2 * kBig + kRoom;
    CHECK(run(read_flac, flac_vorbis(std::string(kBig, 'a')), limit).status == 0);
    CHECK(run(read_flac, flac_vorbis(std::string(kBig, '\xE9')), limit).status == kLimit);
}

TEST_CASE("flac: the holds end with their buffers (two picture blocks one after the other)") {
    // each block is held for itself: together they would not fit the limit, one after the other they do
    const Bytes file = flac_with({fb::picture(3, "image/png", "", 1, 1, 24, 0, Bytes(kBig, std::byte{1})),
                                  fb::picture(4, "image/png", "", 1, 1, 24, 0, Bytes(kBig, std::byte{2}))});
    CHECK(run(read_flac, file, kBig + kBig / 2 + kRoom).status == 0);
    CHECK(run(read_flac, file, kBig / 2).status == kLimit);
}

TEST_CASE("vorbis comment: the decoded size of a base64 picture is held before it is decoded") {
    const size_t image = 30000;
    const fb::Block pic = fb::picture(3, "image/png", "", 1, 1, 24, 0, Bytes(image, std::byte{0x89}));
    const std::string text = fb::base64(pic.payload);
    const Bytes payload = fb::vorbis_comment("ag4", {"METADATA_BLOCK_PICTURE=" + text}).payload;
    const uint64_t charged = 3 + 22 + text.size();   // the vendor, the key and the text of the field
    const auto read = [&](uint64_t limit, uint64_t& used) {
        Limits limits;
        limits.max_memory_per_handle = limit;
        Budget budget(limits);
        Diagnostics diagnostics;
        const auto note = [&] { used = budget.memory.used(); };
        try {
            VorbisCommentRead r = read_vorbis_comment(payload, 0, TextFallback::Windows1252, limits, budget, diagnostics);
            note();
            return r;
        } catch (...) {
            note();
            throw;
        }
    };
    uint64_t used = 0;
    // the text fits, the decoded block (3/4 of it) does not
    CHECK_THROWS_MATCHES(read(charged + 100, used), Failure, Catch::Matchers::Predicate<Failure>([](const Failure& f) { return f.status() == kLimit; }));
    CHECK(used == charged);   // the hold was refused: nothing more was charged
    // both fit: the hold ended with the decoded block, what stays is the strings
    const VorbisCommentRead r = read(charged + 100 + 30100, used);
    CHECK(r.pictures.size() == 1);
    CHECK(used <= charged + 100);
}

TEST_CASE("wav: the raw bytes of a chunk are held before they are read, a text that does not fit is refused") {
    rb::BextSpec bext;
    bext.coding_history = std::string(kBig, 'a');
    const Outcome o = run(read_wav, wav_with({rb::bext(bext)}), kBig / 2);
    CHECK(o.status == kLimit);
    CHECK(o.largest_read < kBig);
    // the payload is held (kBig + the fixed fields) and the text needs kBig more: 1.5 kBig does not fit, 2 kBig does
    const Bytes bext_file = wav_with({rb::bext(bext)});
    CHECK(run(read_wav, bext_file, kBig + kBig / 2 + kRoom / 2).status == kLimit);
    CHECK(run(read_wav, bext_file, 2 * kBig + kRoom).status == 0);

    const Bytes info_a = wav_with({rb::list("INFO", {rb::zstr("INAM", std::string(kBig, 'a'))})});
    const Bytes info_e = wav_with({rb::list("INFO", {rb::zstr("INAM", std::string(kBig, '\xE9'))})});
    CHECK(run(read_wav, info_a, kBig / 2).status == kLimit);   // the list alone does not fit
    CHECK(run(read_wav, info_a, 2 * kBig + kRoom).status == 0);
    CHECK(run(read_wav, info_e, 2 * kBig + kRoom).status == kLimit);   // the text needs 2 kBig
}

TEST_CASE("wav: the holds of the INFO lists end with their buffers") {
    // two lists: each is held for itself and its text stays; the second needs (text 1) + hold + (text 2) = 3 kBig, with the hold of the first 4 kBig
    const Bytes file = wav_with({rb::list("INFO", {rb::zstr("INAM", std::string(kBig, 'a'))}), rb::list("INFO", {rb::zstr("IART", std::string(kBig, 'b'))})});
    CHECK(run(read_wav, file, 3 * kBig + kRoom).status == 0);
}

TEST_CASE("aiff: the raw bytes of a text chunk are held before they are read, a text that does not fit is refused") {
    const Bytes name_a = aiff_with({rb::text("NAME", std::string(kBig, 'a'))});
    const Bytes name_e = aiff_with({rb::text("NAME", std::string(kBig, '\xE9'))});
    const Outcome o = run(read_aiff, name_a, kBig / 2);
    CHECK(o.status == kLimit);
    CHECK(o.largest_read < kBig);
    CHECK(run(read_aiff, name_a, 2 * kBig + kRoom).status == 0);
    CHECK(run(read_aiff, name_e, 2 * kBig + kRoom).status == kLimit);
}

TEST_CASE("aiff: the holds of the text chunks end with their buffers") {
    const Bytes file = aiff_with({rb::text("NAME", std::string(kBig, 'a')), rb::text("ANNO", std::string(kBig, 'b'))});
    CHECK(run(read_aiff, file, 3 * kBig + kRoom).status == 0);   // (text 1) + hold + (text 2); the hold of the first chunk would make it 4 kBig
}

TEST_CASE("asf: the payload of an attribute object is held before it is read, a text that does not fit is refused") {
    const size_t n = 100000;   // bytes of UTF-16: n/2 characters, n/2 bytes of UTF-8 for 'a', n for U+00E9
    const Bytes a = wma_with({}, {asfb::string_attr("WM/AlbumTitle", wide_value(n, false))});
    const Bytes e = wma_with({}, {asfb::string_attr("WM/AlbumTitle", wide_value(n, true))});
    const Outcome o = run(read_asf, a, n / 2);
    CHECK(o.status == kLimit);
    CHECK(o.largest_read < n);
    const uint64_t limit = n + n / 2 + kRoom;   // the object (n) and the text: n/2 fits, n does not
    CHECK(run(read_asf, a, limit).status == 0);
    CHECK(run(read_asf, e, limit).status == kLimit);
}

TEST_CASE("asf: the holds of the attribute objects end with their buffers") {
    // two objects with a binary value of kBig bytes each (no text): the limit allows one at a time
    const Bytes file = wma_with({asfb::bytes_attr("WM/Blob1", Bytes(kBig, std::byte{1}))}, {asfb::bytes_attr("WM/Blob2", Bytes(kBig, std::byte{2}))});
    CHECK(run(read_asf, file, kBig + kBig / 2 + kRoom).status == 0);
    CHECK(run(read_asf, file, kBig / 2).status == kLimit);
}

TEST_CASE("mp4: the value of an item is held before it is read, a text that does not fit is refused") {
    const Bytes a = mp4_with({m4::text_item(m4::cc("nam"), std::string(kBig, 'a'))});
    const Bytes e = mp4_with({m4::text_item(m4::cc("nam"), std::string(kBig, '\xE9'))});
    const Outcome o = run(read_mp4, a, kBig / 2);
    CHECK(o.status == kLimit);
    CHECK(o.largest_read < kBig);
    CHECK(run(read_mp4, a, 2 * kBig + kRoom).status == 0);
    CHECK(run(read_mp4, e, 2 * kBig + kRoom).status == kLimit);
}

TEST_CASE("mp4: the holds of the values end with their buffers") {
    const Bytes file = mp4_with({m4::text_item(m4::cc("nam"), std::string(kBig, 'a')), m4::text_item(m4::cc("ART"), std::string(kBig, 'b'))});
    CHECK(run(read_mp4, file, 3 * kBig + kRoom).status == 0);   // (text 1) + hold + (text 2); the hold of the first value would make it 4 kBig
}

TEST_CASE("mp4: the payload of a user data box is held before it is read, a text that does not fit is refused") {
    const auto file = [](const std::string& value) {
        m4::MovieSpec spec;
        spec.tracks = {m4::tracks::pcm(m4::tracks::Pcm{})};
        spec.moov_extra = m4::udta({m4::qt_text_item(m4::cc("nam"), {m4::qt_string_iso("eng", value)})});
        return m4::file_of(spec).bytes;
    };
    const Bytes a = file(std::string(kBig, 'a'));
    const Outcome o = run(read_mp4, a, kBig / 2);
    CHECK(o.status == kLimit);
    CHECK(o.largest_read < kBig);
    // the box is held (kBig + 4) and the text needs kBig more: 1.5 kBig does not fit, 2 kBig does
    CHECK(run(read_mp4, a, kBig + kBig / 2 + kRoom / 2).status == kLimit);
    CHECK(run(read_mp4, a, 2 * kBig + kRoom).status == 0);
    CHECK(run(read_mp4, file(std::string(kBig, '\xE9')), 2 * kBig + kRoom).status == kLimit);
}

TEST_CASE("flac picture: the description is charged before it is allocated, and its copy in the PictureInfo") {
    const auto read = [&](const std::string& description, uint64_t limit, uint64_t& used) {
        const Bytes payload = fb::picture(3, "image/png", description, 1, 1, 24, 0, Bytes(4, std::byte{1})).payload;
        Limits limits;
        limits.max_memory_per_handle = limit;
        Budget budget(limits);
        try {
            (void)read_flac_picture(payload, 0, limits, budget);
        } catch (...) {
            used = budget.memory.used();
            throw;
        }
        used = budget.memory.used();
    };
    uint64_t used = 0;
    // "image/png" (9), the key "PICTURE" (7), the description (kBig), and the copy of the media type and the description for the PictureInfo
    read(std::string(kBig, 'a'), 2 * kBig + 100, used);
    CHECK(used == 9 + 7 + kBig + 9 + kBig);
    // the description fits, its copy does not
    CHECK_THROWS_MATCHES(read(std::string(kBig, 'a'), kBig + 100, used), Failure,
                         Catch::Matchers::Predicate<Failure>([](const Failure& f) { return f.status() == kLimit; }));
    CHECK(used == 9 + 7 + kBig);
}
