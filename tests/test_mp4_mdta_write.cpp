// SPDX-License-Identifier: LGPL-2.1-or-later
// Step 8b, Task 5: the codec of the QuickTime metadata (`keys` and `ilst`; S28 to S32, S35).  The expected bytes are put together by the MP4 builder.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "formats/mp4_box.hpp"
#include "images/image_info.hpp"
#include "support/mp4_builder.hpp"
#include "support/mp4_vectors.hpp"
#include "tags/mp4_data_atom.hpp"
#include "tags/mp4_mdta_write.hpp"
#include "tags/mp4_meta.hpp"

#include <algorithm>
#include <clocale>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace ag4;
namespace mb = testsupport::mp4b;
namespace mv = testsupport::mp4v;
using mb::Bytes;

namespace {

constexpr const char* kTitle = "com.apple.quicktime.title";
constexpr const char* kArtwork = "com.apple.quicktime.artwork";
constexpr const char* kRating = "com.apple.quicktime.rating.user";

Bytes data(uint32_t type, const Bytes& value, uint32_t locale = 0) { return mb::box("data", mb::cat({mb::u32(type), mb::u32(locale), value})); }
Bytes text(const std::string& value) { return data(1, mb::text(value)); }
Bytes item(uint32_t index, std::initializer_list<Bytes> atoms) { return mb::box_n(index, mb::cat(atoms)); }
Bytes keys(const std::vector<std::string>& names) {
    std::vector<mb::MdtaKey> k;
    for (const std::string& n : names) k.push_back({"mdta", n});
    return mb::keys_atom(k);
}
Bytes ilst(std::initializer_list<Bytes> items) { return mb::box("ilst", mb::cat(items)); }
Bytes f32(uint32_t bits) { return mb::u32(bits); }

// The two boxes in a `meta` of `moov` behind an `ftyp`, read by the reader; the items get the IDs 1, 2, ...
struct Meta {
    Bytes pair, bytes;
    MemorySource src;   // a view of `bytes`
    TagInstance tag;
    Meta(const Meta&) = delete;
    Meta& operator=(const Meta&) = delete;
    explicit Meta(Bytes boxes, bool iso = false)
        : pair(std::move(boxes)), bytes(mb::cat({mb::box("ftyp", mb::text("qt  \0\0\0\0")), mb::box("moov", mb::cat({mb::box("free", mb::zeros(5)), meta_of(pair, iso)}))})), src(bytes) {
        const Limits limits;
        Budget budget(limits);
        const Mp4Walk walk = walk_boxes(src, {0, src.size()}, 0, 0, limits, budget);
        const Mp4Box *k = nullptr, *i = nullptr;
        for (const Mp4Box& b : walk.boxes.back().children.back().children) {
            if (b.type == mp4_type("keys")) k = &b;
            if (b.type == mp4_type("ilst")) i = &b;
        }
        REQUIRE(i != nullptr);
        Diagnostics d;
        tag = read_mp4_mdta(src, k, *i, TextFallback::Windows1252, limits, budget, d).tag;
        uint64_t id = 0;
        for (Item& it : tag.items) it.id = ++id;
    }
    static Bytes meta_of(const Bytes& pair, bool iso) {
        const Bytes inner = mb::cat({mb::hdlr_meta("mdta"), pair});
        return iso ? mb::full_box("meta", 0, 0, inner) : mb::box("meta", inner);
    }
    Mp4MdtaBuilt build(const std::vector<TagChange>& changes, const Limits& limits = {}) const {
        Mp4MdtaBuilt b = build_mp4_mdta(&tag, src, {0, src.size()}, changes, limits);
        CHECK(b.replaces.length == pair.size());
        CHECK(std::equal(pair.begin(), pair.end(), bytes.begin() + static_cast<std::ptrdiff_t>(b.replaces.offset)));
        return b;
    }
};

ItemChange by_id(ItemOp op, uint64_t target, std::string value = {}) {
    ItemChange c;
    c.op = op;
    c.target = target;
    c.text = std::move(value);
    return c;
}
ItemChange set(const std::string& key, const std::string& value, uint64_t target = 100) {
    ItemChange c = by_id(ItemOp::SetText, target, value);
    c.key = key;
    return c;
}
ItemChange raw(const std::string& key, Bytes bytes, uint64_t target = 100) {
    ItemChange c = by_id(ItemOp::SetBytes, target);
    c.key = key;
    c.bytes = std::move(bytes);
    return c;
}
ItemChange picture(Bytes bytes, ImageFormat format, uint64_t target = 100) {
    ItemChange c = by_id(ItemOp::AddPicture, target);
    c.key = kArtwork;
    c.bytes = std::move(bytes);
    c.picture.type = PictureType::FrontCover;
    c.picture.format = format;
    return c;
}
Mp4MdtaBuilt fresh(const std::vector<TagChange>& changes, const Limits& limits = {}) {
    const Bytes none;
    const MemorySource src(none);
    return build_mp4_mdta(nullptr, src, {}, changes, limits);
}

template <class F>
ag4_status status_of(F&& f) {
    try {
        f();
    } catch (const Failure& e) {
        return e.status();
    }
    return AG4_OK;
}
bool contains(const std::vector<std::string>& v, const std::string& part) {
    return std::any_of(v.begin(), v.end(), [&](const std::string& s) { return s.find(part) != std::string::npos; });
}

}  // namespace

TEST_CASE("mp4 mdta write: every codec case of the reference, byte for byte", "[mp4-write][mdta]") {
    size_t run = 0;
    for (const mv::CodecCase8b& c : mv::vectors_8b().codec) {
        // which tag is changed is the planner's: a removal, and a call without a tag, are not seen by the codec; nor are the checks of a picture, which are the API's
        bool plain = c.kind == "mdta";
        for (size_t i = 0; i < c.calls.size(); ++i) {
            const mv::Call& call = c.calls[i];
            if (call.op == "remove" || (call.op == "add" && (i > 0 || c.old))) plain = false;
            if (call.op == "add_picture" && !(call.picture == 3 && call.description.empty())) plain = false;
        }
        if (!c.old && (c.calls.empty() || c.calls[0].op != "add")) plain = false;
        if (!plain) continue;
        ++run;
        INFO(c.kind << " " << c.name);
        std::optional<Meta> meta;
        if (c.old) meta.emplace(mb::cat({*c.old, *c.old_ilst}));
        const size_t items = meta ? meta->tag.items.size() : 0;
        uint64_t next = items;   // the reference counts the values on
        std::vector<TagChange> changes;
        for (const mv::Call& call : c.calls) {
            if (call.op == "field") changes.emplace_back(FieldEdit{static_cast<Field>(call.field), call.text});
            else if (call.op == "append") changes.emplace_back(by_id(ItemOp::AppendText, call.index + 1, *call.text));
            else if (call.op == "replace") changes.emplace_back(by_id(ItemOp::ReplaceText, call.index + 1, *call.text));
            else if (call.op == "remove_item") changes.emplace_back(by_id(ItemOp::Remove, call.index + 1));
            else if (call.op == "add_picture") changes.emplace_back(picture(call.bytes, image_info(call.bytes).format, ++next));
            else if (call.op == "set") changes.emplace_back(set(call.key, *call.text, ++next));
            else if (call.op == "set_bytes") changes.emplace_back(raw(call.key, call.bytes, ++next));
        }
        const ag4_status status = status_of([&] {
            const Mp4MdtaBuilt b = meta ? meta->build(changes) : fresh(changes);
            CHECK(mb::hex_of(b.boxes) == mb::hex_of(mb::cat({c.now, c.now_ilst})));
            const auto told = [&](const char* code) { return std::find(c.messages.begin(), c.messages.end(), code) != c.messages.end(); };
            CHECK(b.unchanged == told("info:unchanged"));
            CHECK(contains(b.infos, "beside") == told("info:field-other-names"));
            CHECK(contains(b.infos, "the further values") == told("info:field-further-values"));
            CHECK(contains(b.warnings, "further values of") == told("warning:further-values"));
            if (b.boxes.empty()) return;
            const Meta again(b.boxes);   // what was written reads back as the replay of the calls says
            const std::vector<Mp4LiveItem> live = mp4_live_mdta(meta ? &meta->tag : nullptr, changes, [&]() -> const ByteSource& { return meta->src; }, {0, meta ? meta->src.size() : 0}, {});
            REQUIRE(live.size() == again.tag.items.size());
            for (size_t i = 0; i < live.size(); ++i) {
                CHECK(live[i].key == again.tag.items[i].key);
                CHECK(live[i].kind == again.tag.items[i].kind);
            }
        });
        // an ID that was never given is the API's: the codec takes it for a fault of the caller
        CHECK(status == (c.refusal == "AG4_NOT_FOUND" ? AG4_INTERNAL : mv::status_named(c.refusal)));
    }
    CHECK(run > 80);
}

TEST_CASE("mp4 mdta write: a key changes alone, and a new one is appended", "[mp4-write][mdta]") {
    const Meta m(mb::cat({keys({kTitle, "a", "unused"}), ilst({item(2, {text("A")}), item(1, {text("Old")})})}));
    CHECK(m.build({set(kTitle, "New")}).boxes == mb::cat({keys({kTitle, "a", "unused"}), ilst({item(2, {text("A")}), item(1, {text("New")})})}));
    CHECK(m.build({set("b", "B"), set("unused", "U", 101)}).boxes ==
          mb::cat({keys({kTitle, "a", "unused", "b"}), ilst({item(2, {text("A")}), item(1, {text("Old")}), item(4, {text("B")}), item(3, {text("U")})})}));
    CHECK(m.build({by_id(ItemOp::Remove, 1)}).boxes == mb::cat({keys({kTitle, "a", "unused"}), ilst({item(1, {text("Old")})})}));
    CHECK(m.build({by_id(ItemOp::Remove, 1), set("a", "again")}).boxes == mb::cat({keys({kTitle, "a", "unused"}), ilst({item(1, {text("Old")}), item(2, {text("again")})})}));
    const Mp4MdtaBuilt same = m.build({set(kTitle, "Old")});
    CHECK(same.unchanged);
    CHECK(fresh({set("a", "A")}).boxes == mb::cat({keys({"a"}), ilst({item(1, {text("A")})})}));
    CHECK(fresh({}).boxes.empty());
    CHECK(fresh({set("a", "A"), by_id(ItemOp::Remove, 100)}).boxes.empty());
    for (const char* key : {"", "#1", "#0", "#123"}) CHECK(status_of([&] { m.build({set(key, "x")}); }) == AG4_INVALID_ARGUMENT);
    for (const char* key : {"#", "#a", "abcd:x"}) CHECK(mp4_valid_mdta_key(key));
}

TEST_CASE("mp4 mdta write: the last item leaves both boxes empty, and so does a removal", "[mp4-write][mdta]") {   // S31
    const Bytes country = mb::full_box("ctry", 0, 0, mb::u32(0));
    for (const bool iso : {false, true}) {
        const Meta m(mb::cat({keys({"a", "b"}), country, ilst({item(1, {text("A")}), item(2, {text("B")})})}), iso);
        const Bytes empty = mb::cat({keys({}), country, ilst({})});
        const Mp4MdtaBuilt b = m.build({by_id(ItemOp::Remove, 1), by_id(ItemOp::Remove, 2)});
        CHECK(b.empty);
        CHECK(b.boxes == empty);
        CHECK(remove_mp4_mdta(m.tag, m.src, {0, m.src.size()}, {}).boxes == empty);
        CHECK(m.build({set("a", "New")}).boxes == mb::cat({keys({"a", "b"}), country, ilst({item(1, {text("New")}), item(2, {text("B")})})}));
    }
    // ilst in front of keys
    const Meta m(mb::cat({ilst({item(1, {text("A")})}), country, keys({"a"})}));
    CHECK(m.build({set("b", "B")}).boxes == mb::cat({ilst({item(1, {text("A")}), item(2, {text("B")})}), country, keys({"a", "b"})}));
    CHECK(m.build({by_id(ItemOp::Remove, 1)}).boxes == mb::cat({ilst({}), country, keys({})}));
}

TEST_CASE("mp4 mdta write: the index of every item stays", "[mp4-write][mdta]") {   // Review Focus 4
    const Bytes entries = mb::keys_atom({{"udta", "\xA9" "cpy"}, {"mdta", "none"}, {"mdta", "a"}});
    const Bytes copyright = item(1, {text("Mine")}), one = item(3, {text("1")}), two = item(3, {text("2")}), orphan = item(9, {text("?")});
    const Meta m(mb::cat({entries, ilst({copyright, one, two, orphan})}));
    REQUIRE(m.tag.items.size() == 4);
    REQUIRE(m.tag.items[3].key == "#9");
    CHECK(m.build({set("new", "n")}).boxes == mb::cat({mb::keys_atom({{"udta", "\xA9" "cpy"}, {"mdta", "none"}, {"mdta", "a"}, {"mdta", "new"}}), ilst({copyright, one, two, orphan, item(4, {text("n")})})}));
    CHECK(m.build({set("\xC2\xA9" "cpy", "Yours")}).boxes == mb::cat({entries, ilst({item(1, {text("Yours")}), one, two, orphan})}));
    const Mp4MdtaBuilt first = m.build({set("a", "x")});
    CHECK(first.boxes == mb::cat({entries, ilst({copyright, item(3, {text("x")}), two, orphan})}));
    CHECK(contains(first.warnings, "1 further values of a"));
    CHECK(m.build({by_id(ItemOp::Remove, 4)}).boxes == mb::cat({entries, ilst({copyright, one, two})}));
    CHECK(status_of([&] { m.build({by_id(ItemOp::ReplaceText, 4, "x")}); }) == AG4_UNSUPPORTED);
    const Meta next(mb::cat({keys({"a"}), ilst({item(2, {text("?")})})}));
    CHECK(status_of([&] { next.build({set("b", "x")}); }) == AG4_UNSUPPORTED);
    CHECK(next.build({by_id(ItemOp::Remove, 1), set("b", "x")}).boxes == mb::cat({keys({"a", "b"}), ilst({item(2, {text("x")})})}));
    // no `keys` at all: the items can go, and take no name
    const Meta bare(ilst({item(1, {text("?")}), item(2, {text("!")})}));
    CHECK(status_of([&] { bare.build({set("b", "x")}); }) == AG4_UNSUPPORTED);
    CHECK(bare.build({by_id(ItemOp::Remove, 1)}).boxes == ilst({item(2, {text("!")})}));
}

TEST_CASE("mp4 mdta write: numbers keep their type and width, texts become UTF-8, the locale stays", "[mp4-write][mdta]") {   // S29
    const auto one = [&](uint32_t type, const Bytes& old, const std::string& now, const Bytes& expected, uint32_t new_type) {
        INFO(type << " " << now);
        const Meta m(mb::cat({keys({"n"}), ilst({item(1, {data(type, old, 7)})})}));
        CHECK(m.build({set("n", now)}).boxes == mb::cat({keys({"n"}), ilst({item(1, {data(new_type, expected, 7)})})}));
    };
    const auto refused = [&](uint32_t type, const Bytes& old, const std::string& now) {
        INFO(type << " " << now);
        const Meta m(mb::cat({keys({"n"}), ilst({item(1, {data(type, old)})})}));
        CHECK(status_of([&] { m.build({set("n", now)}); }) == AG4_VALUE_NOT_REPRESENTABLE);
    };
    one(21, mb::u8(1), "-128", mb::u8(0x80), 21);
    one(22, mb::u16(1), "65535", mb::u16(65535), 22);
    one(77, mb::u32(1), "7", mb::u32(7), 77);
    refused(21, mb::u8(1), "128");
    refused(22, mb::u16(1), "-1");
    refused(66, mb::u16(1), "seven");
    one(23, f32(0), "4.5", f32(0x40900000), 23);
    one(23, f32(0), "4.50", f32(0x40900000), 23);
    one(23, f32(0), "0.1", f32(0x3DCCCCCD), 23);
    one(23, f32(0), "-1.5", f32(0xBFC00000), 23);
    one(23, f32(0), "1e3", f32(0x447A0000), 23);
    one(23, f32(1), "0", f32(0), 23);
    one(24, mb::zeros(8), "0.1", mb::cat({mb::u32(0x3FB99999), mb::u32(0x9999999A)}), 24);
    for (const char* bad : {"abc", "", "+1", "inf", "nan", "1e39", "0.123456789", "1,5", "1.", ".5", " 1", "1 ", "0x10", "1e", "1e-60", "1e99999999999999999999"}) refused(23, f32(0), bad);
    one(2, mb::cat({mb::u16('A')}), "\xC3\xA4", mb::text("\xC3\xA4"), 1);
    one(0, mb::text("A"), "B", mb::text("B"), 1);
    // what is new here
    CHECK(fresh({set(kRating, "4.5")}).boxes == mb::cat({keys({kRating}), ilst({item(1, {data(23, f32(0x40900000))})})}));
    CHECK(status_of([&] { fresh({set(kRating, "abc")}); }) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(fresh({set("com.apple.quicktime.location.role", "1")}).boxes == mb::cat({keys({"com.apple.quicktime.location.role"}), ilst({item(1, {data(22, mb::u32(1))})})}));
    CHECK(fresh({raw("blob", mb::u16(0x0102))}).boxes == mb::cat({keys({"blob"}), ilst({item(1, {data(0, mb::u16(0x0102))})})}));
}

TEST_CASE("mp4 mdta write: several values, and boxes beside them", "[mp4-write][mdta]") {
    const Bytes info = mb::full_box("itif", 0, 0, mb::u32(5));
    const Meta m(mb::cat({keys({"title"}), ilst({mb::box("free", mb::zeros(3)), item(1, {info, text("One"), text("Two"), text("Three")})})}));
    const auto with = [&](std::initializer_list<Bytes> values) { return mb::cat({keys({"title"}), ilst({mb::box("free", mb::zeros(3)), item(1, {info, mb::cat(values)})})}); };
    CHECK(m.build({by_id(ItemOp::ReplaceText, 2, "2")}).boxes == with({text("One"), text("2"), text("Three")}));
    CHECK(m.build({by_id(ItemOp::Remove, 2)}).boxes == with({text("One"), text("Three")}));
    CHECK(m.build({by_id(ItemOp::AppendText, 1, "Four")}).boxes == with({text("One"), text("Two"), text("Three"), text("Four")}));
    const Mp4MdtaBuilt field = m.build({FieldEdit{Field::Title, "Only"}});
    CHECK(field.boxes == with({text("Only")}));
    CHECK(contains(field.infos, "further values of title"));
    CHECK(status_of([&] { m.build({FieldEdit{Field::Title, "Only"}, by_id(ItemOp::ReplaceText, 3, "x")}); }) == AG4_UNSUPPORTED);
    const std::vector<Mp4LiveItem> live = mp4_live_mdta(&m.tag, {set("b", "B", 77), by_id(ItemOp::Remove, 1)}, [&]() -> const ByteSource& { return m.src; }, {0, m.src.size()}, {});
    REQUIRE(live.size() == 3);
    CHECK(live[0].ids == std::vector<uint64_t>{2});
    CHECK(live[2].key == "b");
    CHECK(live[2].ids == std::vector<uint64_t>{77});
    // an item without a value gets one
    const Meta hollow(mb::cat({keys({"title"}), ilst({item(1, {info})})}));
    CHECK(hollow.build({set("title", "T")}).boxes == mb::cat({keys({"title"}), ilst({item(1, {info, text("T")})})}));
}

TEST_CASE("mp4 mdta write: the artwork by the rules of covr", "[mp4-write][mdta]") {   // S30
    const Bytes jpeg = mb::text("\xFF\xD8\xFF\xE0 one"), png = mb::text("\x89PNG\r\n\x1A\n two"), other = mb::text("RIFF....WEBP");
    const Meta m(mb::cat({keys({"a", kArtwork}), ilst({item(2, {data(13, jpeg)}), item(1, {text("A")})})}));
    CHECK(m.build({picture(png, ImageFormat::Png)}).boxes == mb::cat({keys({"a", kArtwork}), ilst({item(2, {data(13, jpeg), data(14, png)}), item(1, {text("A")})})}));
    CHECK(fresh({picture(other, ImageFormat::WebP)}).boxes == mb::cat({keys({kArtwork}), ilst({item(1, {data(0, other)})})}));
    CHECK(m.build({by_id(ItemOp::Remove, 1)}).boxes == mb::cat({keys({"a", kArtwork}), ilst({item(1, {text("A")})})}));
    CHECK(status_of([&] { m.build({set(kArtwork, "x")}); }) == AG4_UNSUPPORTED);
    CHECK(status_of([&] { m.build({by_id(ItemOp::ReplaceText, 1, "x")}); }) == AG4_UNSUPPORTED);
    CHECK(status_of([&] { m.build({by_id(ItemOp::AppendText, 1, "x")}); }) == AG4_UNSUPPORTED);
}

TEST_CASE("mp4 mdta write: the names of the fields", "[mp4-write][mdta]") {   // S35
    const std::vector<std::pair<Field, std::string>> names = {
        {Field::Title, kTitle}, {Field::Artist, "com.apple.quicktime.artist"}, {Field::Album, "com.apple.quicktime.album"}, {Field::AlbumArtist, "album_artist"}, {Field::Composer, "composer"},
        {Field::Genre, "com.apple.quicktime.genre"}, {Field::Year, "com.apple.quicktime.creationdate"}, {Field::Date, "com.apple.quicktime.creationdate"}, {Field::Track, "track"}, {Field::Disc, "disc"},
        {Field::Comment, "com.apple.quicktime.comment"}, {Field::Copyright, "com.apple.quicktime.copyright"}, {Field::Encoder, "com.apple.quicktime.software"}};
    for (const auto& [field, name] : names) CHECK(fresh({FieldEdit{field, "1999"}}).boxes == mb::cat({keys({name}), ilst({item(1, {text("1999")})})}));
    for (const Field f : {Field::Isrc, Field::Lyrics, Field::Rating, Field::Bpm, Field::Compilation, Field::ReplayGainTrack}) CHECK(status_of([&] { mp4_check_mdta_field(f, nullptr); }) == AG4_UNSUPPORTED);
    const Meta bare(mb::cat({keys({"title"}), ilst({item(1, {text("Old")})})}));
    CHECK(bare.build({FieldEdit{Field::Title, "New"}}).boxes == mb::cat({keys({"title"}), ilst({item(1, {text("New")})})}));
    const Meta both(mb::cat({keys({"title", kTitle}), ilst({item(1, {text("Old")}), item(2, {text("Older")})})}));
    const Mp4MdtaBuilt b = both.build({FieldEdit{Field::Title, "New"}});
    CHECK(b.boxes == mb::cat({keys({"title", kTitle}), ilst({item(2, {text("New")})})}));
    CHECK(contains(b.infos, "the item title was removed"));
    CHECK(both.build({FieldEdit{Field::Title, std::nullopt}}).empty);

    const Meta track(mb::cat({keys({"track", "a"}), ilst({item(1, {text("3/9")}), item(2, {text("A")})})}));
    const auto becomes = [&](const std::vector<TagChange>& changes, const std::string& now) {
        INFO(now);
        CHECK(track.build(changes).boxes == mb::cat({keys({"track", "a"}), now.empty() ? ilst({item(2, {text("A")})}) : ilst({item(1, {text(now)}), item(2, {text("A")})})}));
    };
    becomes({FieldEdit{Field::Track, "5"}}, "5/9");
    becomes({FieldEdit{Field::Track, "5/"}}, "5");
    becomes({FieldEdit{Field::Track, "5/12"}}, "5/12");
    becomes({FieldEdit{Field::Track, "A1"}}, "A1/9");
    becomes({FieldEdit{Field::TrackTotal, "20"}}, "3/20");
    becomes({FieldEdit{Field::TrackTotal, std::nullopt}}, "3");
    becomes({FieldEdit{Field::Track, std::nullopt}}, "/9");
    becomes({FieldEdit{Field::Track, std::nullopt}, FieldEdit{Field::TrackTotal, std::nullopt}}, "");
    CHECK(status_of([&] { mp4_check_mdta_field(Field::Track, std::make_unique<std::string>("1/2/3").get()); }) == AG4_INVALID_ARGUMENT);
    CHECK(status_of([&] { mp4_check_mdta_field(Field::TrackTotal, std::make_unique<std::string>("1/2").get()); }) == AG4_INVALID_ARGUMENT);
}

TEST_CASE("mp4 mdta write: the limits and the damaged tag", "[mp4-write][mdta]") {
    Limits limits;
    limits.max_items_per_tag = 3;
    const Meta m(mb::cat({keys({"a", "b", "c"}), ilst({item(1, {text("A")})})}));
    CHECK(status_of([&] { m.build({set("d", "D")}, limits); }) == AG4_LIMIT_EXCEEDED);   // the entries of `keys` count, else the file could not be read again
    CHECK(status_of([&] { m.build({set("c", "C")}, limits); }) == AG4_OK);
    const Meta damaged(mb::cat({mb::full_box("keys", 0, 0, mb::cat({mb::u32(2), mb::u32(9), mb::text("mdta"), mb::text("a")})), ilst({item(1, {text("A")})})}));
    REQUIRE(damaged.tag.damaged);
    CHECK(status_of([&] { damaged.build({set("a", "x")}); }) == AG4_UNSUPPORTED);
    CHECK(remove_mp4_mdta(damaged.tag, damaged.src, {0, damaged.src.size()}, {}).boxes == mb::cat({keys({}), ilst({})}));
}

TEST_CASE("mp4 mdta: a decimal number does not follow the locale of the program", "[mp4-write][mdta]") {
    const std::string before = std::setlocale(LC_ALL, nullptr);
    const bool german = std::setlocale(LC_ALL, "de-DE") != nullptr || std::setlocale(LC_ALL, "de_DE.UTF-8") != nullptr;
    const std::string shown = mp4w::real_text(4.5, true);
    const Bytes stored = mp4w::real("x", "4.5", 4);
    std::setlocale(LC_ALL, before.c_str());
    if (!german) WARN("no German locale on this system: the test shows nothing here");
    CHECK(shown == "4.5");
    CHECK(stored == f32(0x40900000));
}
