// SPDX-License-Identifier: LGPL-2.1-or-later
// Step 8b, Task 4: the codec of the QuickTime text items and the 3GPP asset boxes (S20 to S27, S35).  The expected bytes are put together by the MP4 builder.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "formats/mp4_box.hpp"
#include "images/image_info.hpp"
#include "support/mp4_builder.hpp"
#include "support/mp4_vectors.hpp"
#include "tags/mp4_udta.hpp"
#include "tags/mp4_udta_write.hpp"
#include "text/encoding.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <vector>

using namespace ag4;
namespace mb = testsupport::mp4b;
namespace mv = testsupport::mp4v;
using mb::Bytes;

namespace {

constexpr TagType kQt = TagType::Mp4Udta, kAsset = TagType::Asset3gpp;

// A run of boxes alone in a source, read by the reader; the items get the IDs 1, 2, ...
struct Run {
    TagType type;
    Bytes bytes;
    MemorySource src;   // a view of `bytes`
    std::optional<TagInstance> tag;
    Run(const Run&) = delete;
    Run& operator=(const Run&) = delete;
    Run(TagType t, Bytes run) : type(t), bytes(std::move(run)), src(bytes) {
        if (bytes.empty()) return;
        const Limits limits;
        Budget budget(limits);
        const Mp4Walk walk = walk_boxes(src, {0, src.size()}, 0, 0, limits, budget);
        Mp4Box all;
        all.range = all.payload = {0, src.size()};
        Diagnostics d;
        tag = (t == kQt ? read_qt_udta(src, all, walk.boxes, limits, budget, d) : read_3gpp_assets(src, all, walk.boxes, limits, budget, d)).tag;
        uint64_t id = 0;
        for (Item& i : tag->items) i.id = ++id;
    }
    const TagInstance* get() const { return tag ? &*tag : nullptr; }
    Mp4UserDataBuilt build(const std::vector<TagChange>& changes, const Limits& limits = {}) const { return build_mp4_user_data(type, get(), src, changes, limits); }
    std::vector<Mp4LiveItem> live(const std::vector<TagChange>& changes) const {
        return mp4_live_user_data(type, get(), changes, [&]() -> const ByteSource& { return src; }, Limits());
    }
};

ItemChange by_id(ItemOp op, uint64_t target, std::string text = {}) {
    ItemChange c;
    c.op = op;
    c.target = target;
    c.text = std::move(text);
    return c;
}
ItemChange set(const std::string& key, const std::string& language, const std::string& text, uint64_t target = 100) {
    ItemChange c = by_id(ItemOp::SetText, target, text);
    c.key = key;
    c.language = language;
    return c;
}
ItemChange raw(const std::string& key, Bytes bytes, uint64_t target = 100) {
    ItemChange c = by_id(ItemOp::SetBytes, target);
    c.key = key;
    c.bytes = std::move(bytes);
    return c;
}
ItemChange picture(Bytes bytes, uint64_t target) {
    ItemChange c = by_id(ItemOp::AddPicture, target);
    c.key = "thmb";
    c.bytes = std::move(bytes);
    c.picture.type = PictureType::Other;
    c.picture.format = image_info(c.bytes).format;
    return c;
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

const std::string kNam = "\xC2\xA9nam";
Bytes nam(const std::vector<mb::QtString>& strings) { return mb::qt_text_item(mb::cc("nam"), strings).bytes; }
Bytes item(const char* three, const std::string& text, const char* language = "und") { return mb::qt_text_item(mb::cc(three), {mb::qt_string_iso(language, text)}).bytes; }
Bytes titl(const char* language, const std::string& text) { return mb::asset_text("titl", language, text).bytes; }

}  // namespace

TEST_CASE("mp4 user data write: every codec case of the reference, byte for byte", "[mp4-write][udta]") {
    size_t run = 0;
    for (const mv::CodecCase8b& c : mv::vectors_8b().codec) {
        // which tag is changed is the planner's: a removal, and a call without a tag, are not seen by the codec; nor are the checks of a picture, which are the API's
        bool plain = c.kind != "mdta";
        for (size_t i = 0; i < c.calls.size(); ++i) {
            const mv::Call& call = c.calls[i];
            if (call.op == "remove" || (call.op == "add" && (i > 0 || c.old))) plain = false;
            if (call.op == "field" && call.field > 22) plain = false;
            if (call.op == "add_picture" && !(c.kind == "3gpp" && call.bytes.size() > 2 && call.picture == 0 && call.description.empty() && image_info(call.bytes).format == ImageFormat::Jpeg)) plain = false;
        }
        if (!c.old && (c.calls.empty() || c.calls[0].op != "add")) plain = false;
        if (!plain) continue;
        ++run;
        INFO(c.kind << " " << c.name);
        const Run run_of(c.kind == "udta" ? kQt : kAsset, c.old.value_or(Bytes{}));
        const size_t items = run_of.tag ? run_of.tag->items.size() : 0;
        uint64_t next = items;   // the reference counts the values on
        std::vector<TagChange> changes;
        for (const mv::Call& call : c.calls) {
            if (call.op == "field") changes.push_back(FieldEdit{static_cast<Field>(call.field), call.text});
            else if (call.op == "append") changes.push_back(by_id(ItemOp::AppendText, call.index + 1, *call.text));
            else if (call.op == "replace") changes.push_back(by_id(ItemOp::ReplaceText, call.index + 1, *call.text));
            else if (call.op == "remove_item") changes.push_back(by_id(ItemOp::Remove, call.index + 1));
            else if (call.op == "add_picture") changes.push_back(picture(call.bytes, ++next));
            else if (call.op == "set") changes.push_back(set(call.key, call.language, *call.text, ++next));
            else if (call.op == "set_bytes") changes.push_back(raw(call.key, call.bytes, ++next));
        }
        const ag4_status status = status_of([&] {
            const Mp4UserDataBuilt b = run_of.build(changes);
            CHECK(mb::hex_of(b.boxes) == mb::hex_of(c.now));
            const auto told = [&](const char* code) { return std::find(c.messages.begin(), c.messages.end(), code) != c.messages.end(); };
            CHECK(b.unchanged == told("info:unchanged"));
            CHECK(contains(b.infos, "beside") == told("info:field-other-names"));
            CHECK(contains(b.infos, "the further texts") == told("info:field-further-values"));
            CHECK(contains(b.warnings, "further values of") == (told("warning:further-values") && !b.unchanged));
            CHECK(contains(b.infos, "language und now") == told("info:language-und"));
            if (b.boxes.empty() || run_of.live(changes).empty()) return;   // boxes without an item are no tag
            const Run again(run_of.type, b.boxes);   // what was written reads back as the replay of the calls says
            const std::vector<Mp4LiveItem> live = run_of.live(changes);
            REQUIRE(live.size() == again.tag->items.size());
            for (size_t i = 0; i < live.size(); ++i) {
                CHECK(live[i].key == again.tag->items[i].key);
                CHECK(live[i].kind == again.tag->items[i].kind);
                CHECK(live[i].language == again.tag->items[i].language);
            }
        });
        // an ID that was never given is the API's: the codec takes it for a fault of the caller
        CHECK(status == (c.refusal == "AG4_NOT_FOUND" ? AG4_INTERNAL : mv::status_named(c.refusal)));
    }
    CHECK(run > 120);
}

TEST_CASE("mp4 user data write: Mac OS Roman is the inverse of its decoder for every byte", "[mp4-write][udta]") {
    for (int v = 1; v < 256; ++v) {
        const std::array<std::byte, 1> one{static_cast<std::byte>(v)};
        const std::string text = decode_text(one, Encoding::MacRoman, TextFallback::Latin1).utf8;
        INFO(v);
        CHECK(encode_mac_roman(text) == Bytes{one[0]});
    }
    CHECK(encode_mac_roman("\xE2\x82\xAC") == Bytes{std::byte{0xDB}});   // the euro sign
    CHECK_FALSE(encode_mac_roman("\xC5\x91"));                          // o with a double acute
    CHECK_FALSE(encode_mac_roman("a\xC2\x80"));                         // a control character is no byte of the upper half
}

TEST_CASE("mp4 user data write: one of three languages changes alone", "[mp4-write][udta]") {   // Review Focus 2
    const Bytes japanese = {std::byte{0x83}, std::byte{0x65}, std::byte{0x83}, std::byte{0x58}, std::byte{0x83}, std::byte{0x67}};
    const mb::QtString english = mb::qt_string_iso("eng", "English"), mac_japanese = mb::qt_string_mac(11, japanese, ""), german = mb::qt_string_iso("deu", "Deutsch");
    const Run run(kQt, mb::cat({item("ART", "Artist"), nam({english, mac_japanese, german}), item("cmt", "Comment")}));
    const auto with = [&](const std::vector<mb::QtString>& strings) { return mb::cat({item("ART", "Artist"), nam(strings), item("cmt", "Comment")}); };
    CHECK(run.build({set(kNam, "eng", "New")}).boxes == with({mb::qt_string_iso("eng", "New"), mac_japanese, german}));
    CHECK(run.build({set(kNam, "", "New")}).boxes == with({mb::qt_string_iso("eng", "New"), mac_japanese, german}));   // the first record keeps its language
    CHECK(run.build({set(kNam, "deu", "Neu")}).boxes == with({english, mac_japanese, mb::qt_string_iso("deu", "Neu")}));
    CHECK(run.build({set(kNam, "fra", "Titre")}).boxes == with({english, mac_japanese, german, mb::qt_string_iso("fra", "Titre")}));
    CHECK(run.build({by_id(ItemOp::Remove, 2)}).boxes == with({mac_japanese, german}));
    CHECK(run.build({by_id(ItemOp::ReplaceText, 4, "Neu")}).boxes == with({english, mac_japanese, mb::qt_string_iso("deu", "Neu")}));
    CHECK(run.build({by_id(ItemOp::Remove, 2), by_id(ItemOp::Remove, 3), by_id(ItemOp::Remove, 4)}).boxes == mb::cat({item("ART", "Artist"), item("cmt", "Comment")}));
    // the field is all of its texts
    const Mp4UserDataBuilt field = run.build({FieldEdit{Field::Title, "One"}});
    CHECK(field.boxes == with({mb::qt_string_iso("eng", "One")}));
    CHECK(contains(field.infos, "the further texts of " + kNam));
    // the same text again is no change
    const Mp4UserDataBuilt same = run.build({set(kNam, "eng", "English")});
    CHECK(same.unchanged);
    CHECK(same.infos.empty());
    // the live items show what the save will hold
    const std::vector<Mp4LiveItem> live = run.live({set(kNam, "fra", "Titre", 77), by_id(ItemOp::Remove, 2)});
    REQUIRE(live.size() == 5);
    CHECK(live[1].language == "mac:11");
    CHECK(live[1].kind == ItemKind::Binary);
    CHECK(live[3].language == "fra");
    CHECK(live[3].ids == std::vector<uint64_t>{77});
}

TEST_CASE("mp4 user data write: the languages of a text and what they can hold", "[mp4-write][udta]") {   // S22
    const auto roman = [](const std::string& text) { return *encode_mac_roman(text); };
    const std::string a = "\xC3\xA4", o = "\xC5\x91";   // in Mac OS Roman, and not
    const Run mac(kQt, nam({mb::qt_string_mac(0, roman("Old"), "Old")}));
    CHECK(mac.build({set(kNam, "", a)}).boxes == nam({mb::qt_string_mac(0, roman(a), a)}));
    CHECK(mac.build({set(kNam, "mac:0", a)}).boxes == nam({mb::qt_string_mac(0, roman(a), a)}));
    const Mp4UserDataBuilt und = mac.build({set(kNam, "", o)});
    CHECK(und.boxes == nam({mb::qt_string_iso("und", o)}));
    CHECK(contains(und.infos, "mac:0"));
    CHECK(status_of([&] { mac.build({set(kNam, "mac:0", o)}); }) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status_of([&] { mp4_check_user_data_item(kQt, kNam, "mac:0", &o); }) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status_of([&] { mp4_check_user_data_item(kQt, kNam, "mac:11", &a); }) == AG4_VALUE_NOT_REPRESENTABLE);
    // another script: the bytes are the caller's
    const Bytes record = mb::cat({mb::u16(11), Bytes{std::byte{0x83}, std::byte{0x65}}});
    CHECK(mac.build({raw(kNam, record)}).boxes == nam({mb::qt_string_mac(0, roman("Old"), ""), mb::qt_string_mac(11, Bytes{std::byte{0x83}, std::byte{0x65}}, "")}));
    CHECK(status_of([&] { mac.build({raw(kNam, Bytes(1))}); }) == AG4_VALUE_NOT_REPRESENTABLE);
    // two records of the language und would be one too many
    const Run both(kQt, nam({mb::qt_string_mac(0, roman("Old"), ""), mb::qt_string_iso("und", "Und")}));
    CHECK(status_of([&] { both.build({set(kNam, "", o)}); }) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(both.build({FieldEdit{Field::Title, o}}).boxes == nam({mb::qt_string_iso("und", o)}));
    // UTF-16 becomes UTF-8
    const Run wide(kQt, nam({mb::qt_string_utf16("deu", u"Alt", "Alt")}));
    CHECK(wide.build({set(kNam, "", a)}).boxes == nam({mb::qt_string_iso("deu", a)}));
    // a new item; the longest text
    const Run none(kQt, {});
    CHECK(none.build({set(kNam, "", std::string(65535, 'x'))}).boxes == nam({mb::qt_string_iso("und", std::string(65535, 'x'))}));
    CHECK(status_of([&] { none.build({set(kNam, "", std::string(65536, 'x'))}); }) == AG4_VALUE_TOO_LARGE);
    CHECK(none.build({set(kNam, "mac:unspecified", "x")}).boxes == nam({mb::qt_string_mac(0x7FFF, roman("x"), "x")}));
    CHECK(none.build({set(kNam, "", "")}).boxes == nam({mb::qt_string_iso("und", "")}));
    CHECK(none.build({set(kNam, "", "x"), by_id(ItemOp::Remove, 100)}).boxes.empty());
    for (const char* language : {"EN", "en", "ENG", "mac:", "mac:1024", "mac:01", "mac:x", "english"}) CHECK(status_of([&] { mp4_check_user_data_item(kQt, kNam, language, nullptr); }) == AG4_INVALID_ARGUMENT);
    for (const char* key : {"titl", "nam", "\xC2\xA9na", ""}) CHECK(status_of([&] { mp4_check_user_data_item(kQt, key, "", nullptr); }) == AG4_INVALID_ARGUMENT);
    CHECK(status_of([&] { mac.build({by_id(ItemOp::AppendText, 1, "more")}); }) == AG4_UNSUPPORTED);
}

TEST_CASE("mp4 user data write: bytes behind the last record stay last, and a box without a record takes one", "[mp4-write][udta]") {
    const Bytes text = mb::cat({mb::u16(1), mb::u16(0x55C4), mb::text("a")});
    const Run run(kQt, mb::cat({mb::box(mb::cc("nam"), mb::cat({text, mb::zeros(3)})), mb::box(mb::cc("alb"), {})}));
    const Bytes more = mb::cat({mb::u16(1), mb::u16(0x15C7), mb::text("b")});
    CHECK(run.build({set(kNam, "eng", "b")}).boxes == mb::cat({mb::box(mb::cc("nam"), mb::cat({text, more, mb::zeros(3)})), mb::box(mb::cc("alb"), {})}));
    CHECK(run.build({FieldEdit{Field::Album, "c"}}).boxes == mb::cat({mb::box(mb::cc("nam"), mb::cat({text, mb::zeros(3)})), item("alb", "c")}));
}

TEST_CASE("mp4 user data write: every kind of 3GPP box by its text", "[mp4-write][udta]") {   // S24
    const Bytes image = mb::text("\xFF\xD8\xFF\xE0picture");
    const Run run(kAsset, mb::cat({titl("eng", "Title"), titl("deu", "Titel"), mb::asset_albm("eng", "Album", 7u).bytes, mb::asset_rtng("BBFC", "PG13", "eng", "Info").bytes,
                                   mb::asset_clsf("CLSF", 5, "eng", "Class").bytes, mb::asset_loci("eng", "Place", 1, 65536, -65536, 3, "Earth", "Notes").bytes,
                                   mb::asset_kywd("eng", {"one", "two"}).bytes, mb::asset_yrrc(2003).bytes, mb::asset_urat(30).bytes, mb::asset_thmb(image).bytes}));
    REQUIRE(run.tag->items.size() == 10);
    const auto check = [&](const std::vector<TagChange>& changes, const Bytes& old, const Bytes& now) {
        const Bytes built = run.build(changes).boxes;
        const auto at = std::search(run.bytes.begin(), run.bytes.end(), old.begin(), old.end());
        CHECK(built == mb::cat({Bytes(run.bytes.begin(), at), now, Bytes(at + static_cast<std::ptrdiff_t>(old.size()), run.bytes.end())}));
    };
    check({set("titl", "", "New")}, titl("eng", "Title"), titl("eng", "New"));
    check({set("titl", "deu", "Neu")}, titl("deu", "Titel"), titl("deu", "Neu"));
    check({set("albm", "", "New")}, mb::asset_albm("eng", "Album", 7u).bytes, mb::asset_albm("eng", "New", 7u).bytes);
    check({FieldEdit{Field::Album, "New"}}, mb::asset_albm("eng", "Album", 7u).bytes, mb::asset_albm("eng", "New", 7u).bytes);
    check({set("rtng", "eng", "New")}, mb::asset_rtng("BBFC", "PG13", "eng", "Info").bytes, mb::asset_rtng("BBFC", "PG13", "eng", "New").bytes);
    check({set("clsf", "", "New")}, mb::asset_clsf("CLSF", 5, "eng", "Class").bytes, mb::asset_clsf("CLSF", 5, "eng", "New").bytes);
    check({set("loci", "", "New")}, mb::asset_loci("eng", "Place", 1, 65536, -65536, 3, "Earth", "Notes").bytes, mb::asset_loci("eng", "New", 1, 65536, -65536, 3, "Earth", "Notes").bytes);
    check({set("kywd", "", "three")}, mb::asset_kywd("eng", {"one", "two"}).bytes, mb::asset_kywd("eng", {"three"}).bytes);
    check({by_id(ItemOp::AppendText, 7, "three")}, mb::asset_kywd("eng", {"one", "two"}).bytes, mb::asset_kywd("eng", {"one", "two", "three"}).bytes);
    check({set("yrrc", "", "65535")}, mb::asset_yrrc(2003).bytes, mb::asset_yrrc(65535).bytes);
    check({set("urat", "", "255")}, mb::asset_urat(30).bytes, mb::asset_urat(255).bytes);
    CHECK(run.build({set("titl", "fra", "Titre")}).boxes == mb::cat({run.bytes, titl("fra", "Titre")}));
    CHECK(run.build({set("perf", "", "P")}).boxes == mb::cat({run.bytes, mb::asset_text("perf", "und", "P").bytes}));
    CHECK(run.build({by_id(ItemOp::Remove, 1), by_id(ItemOp::Remove, 10)}).boxes ==
          Bytes(run.bytes.begin() + static_cast<std::ptrdiff_t>(titl("eng", "Title").size()), run.bytes.end() - static_cast<std::ptrdiff_t>(mb::asset_thmb(image).bytes.size())));

    const auto refused = [&](const std::vector<TagChange>& changes) { return status_of([&] { run.build(changes); }); };
    CHECK(refused({set("yrrc", "", "65536")}) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(refused({set("yrrc", "", "2003-05-01")}) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(refused({set("urat", "", "256")}) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(refused({set("urat", "eng", "1")}) == AG4_INVALID_ARGUMENT);
    CHECK(refused({set("titl", "mac:0", "x")}) == AG4_INVALID_ARGUMENT);
    CHECK(refused({set("titl", "", std::string("a\0b", 3))}) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(refused({set("thmb", "", "x")}) == AG4_UNSUPPORTED);
    CHECK(refused({set("rtng", "deu", "x")}) == AG4_UNSUPPORTED);
    CHECK(refused({by_id(ItemOp::AppendText, 1, "x")}) == AG4_UNSUPPORTED);
    const Run none(kAsset, {});
    for (const char* key : {"rtng", "clsf", "loci"}) CHECK(status_of([&] { none.build({set(key, "", "x")}); }) == AG4_UNSUPPORTED);
}

TEST_CASE("mp4 user data write: the limits of the keywords", "[mp4-write][udta]") {
    const Run none(kAsset, {});
    std::vector<TagChange> changes{set("kywd", "", "0")};
    std::vector<std::string> words{"0"};
    for (int i = 1; i < 255; ++i) {
        changes.push_back(by_id(ItemOp::AppendText, 100, std::to_string(i)));
        words.push_back(std::to_string(i));
    }
    CHECK(none.build(changes).boxes == mb::asset_kywd("und", words).bytes);
    changes.push_back(by_id(ItemOp::AppendText, 100, "one more"));
    CHECK(status_of([&] { none.build(changes); }) == AG4_VALUE_TOO_LARGE);
    CHECK(none.build({set("kywd", "", std::string(254, 'x'))}).boxes == mb::asset_kywd("und", {std::string(254, 'x')}).bytes);
    CHECK(status_of([&] { none.build({set("kywd", "", std::string(255, 'x'))}); }) == AG4_VALUE_TOO_LARGE);
    // bytes behind the list are no keyword and do not become one
    const Bytes body = mb::cat({mb::u16(0x55C4), mb::u8(1), mb::u8(2), mb::text("a"), mb::zeros(1), mb::u8(9)});
    const Run junk(kAsset, mb::full_box("kywd", 0, 0, body));
    CHECK(junk.build({by_id(ItemOp::AppendText, 1, "b")}).boxes == mb::asset_kywd("und", {"a", "b"}).bytes);
}

TEST_CASE("mp4 user data write: 3GPP boxes by their bytes", "[mp4-write][udta]") {   // S25
    const Run run(kAsset, mb::cat({titl("eng", "Title"), titl("deu", "Titel")}));
    const auto body = [](const Bytes& box) { return Bytes(box.begin() + 12, box.end()); };
    CHECK(run.build({raw("titl", body(titl("deu", "Neu")))}).boxes == mb::cat({titl("eng", "Title"), titl("deu", "Neu")}));
    CHECK(run.build({raw("titl", body(titl("fra", "Titre")))}).boxes == mb::cat({run.bytes, titl("fra", "Titre")}));
    const std::vector<std::pair<const char*, Bytes>> boxes = {
        {"rtng", mb::asset_rtng("BBFC", "PG13", "eng", "I").bytes}, {"clsf", mb::asset_clsf("CLSF", 5, "eng", "C").bytes}, {"loci", mb::asset_loci("eng", "P", 1, 1, 2, 3, "E", "N").bytes},
        {"kywd", mb::asset_kywd("eng", {"one"}).bytes},             {"yrrc", mb::asset_yrrc(1).bytes},                     {"urat", mb::asset_urat(1).bytes},
        {"albm", mb::asset_albm("eng", "A", 1u).bytes}};
    for (const auto& [key, box] : boxes) {
        INFO(key);
        CHECK(run.build({raw(key, body(box))}).boxes == mb::cat({run.bytes, box}));
        // whatever is cut off: refused, or it reads as an undamaged box
        for (size_t n = 0; n < box.size() - 12; ++n) {
            const Bytes cut(box.begin() + 12, box.begin() + 12 + static_cast<std::ptrdiff_t>(n));
            const ag4_status status = status_of([&] { run.build({raw(key, cut)}); });
            CHECK((status == AG4_OK || status == AG4_VALUE_NOT_REPRESENTABLE));
            CHECK(status_of([&] { mp4_check_user_data_bytes(kAsset, key, cut); }) == status);
        }
        CHECK(status_of([&] { run.build({raw(key, Bytes(1))}); }) == AG4_VALUE_NOT_REPRESENTABLE);
    }
}

TEST_CASE("mp4 user data write: opaque and damaged boxes", "[mp4-write][udta]") {   // S20
    Bytes other = titl("eng", "Title");
    other[8] = std::byte{1};   // a version the reader does not know: opaque, and the tag is sound
    const Run run(kAsset, mb::cat({other, mb::asset_text("perf", "eng", "P").bytes}));
    REQUIRE(run.tag->items.at(0).kind == ItemKind::Opaque);
    REQUIRE_FALSE(run.tag->damaged);
    CHECK(run.build({set("perf", "", "Q")}).boxes == mb::cat({other, mb::asset_text("perf", "eng", "Q").bytes}));
    CHECK(run.build({by_id(ItemOp::Remove, 1)}).boxes == mb::asset_text("perf", "eng", "P").bytes);
    CHECK(run.build({FieldEdit{Field::Title, "New"}}).boxes == mb::cat({titl("und", "New"), mb::asset_text("perf", "eng", "P").bytes}));
    CHECK(run.build({by_id(ItemOp::ReplaceText, 1, "New")}).boxes == mb::cat({titl("und", "New"), mb::asset_text("perf", "eng", "P").bytes}));
    const Run damaged(kAsset, mb::cat({mb::box("titl", mb::zeros(5)), mb::asset_text("perf", "eng", "P").bytes}));
    REQUIRE(damaged.tag->damaged);
    CHECK(status_of([&] { damaged.build({set("perf", "", "Q")}); }) == AG4_UNSUPPORTED);
}

TEST_CASE("mp4 user data write: the names of the fields", "[mp4-write][udta]") {   // S35
    const Run none(kQt, {}), no_asset(kAsset, {});
    const std::vector<std::pair<Field, const char*>> qt = {{Field::Title, "nam"}, {Field::Artist, "ART"}, {Field::Album, "alb"}, {Field::Genre, "gen"}, {Field::Composer, "com"}, {Field::Date, "day"},
                                                           {Field::Year, "day"}, {Field::Comment, "cmt"}, {Field::Copyright, "cpy"}, {Field::Encoder, "swr"}, {Field::Isrc, "isr"}};
    for (const auto& [field, three] : qt) CHECK(none.build({FieldEdit{field, "1999"}}).boxes == item(three, "1999"));
    const std::vector<std::pair<Field, const char*>> asset = {{Field::Title, "titl"}, {Field::Artist, "perf"}, {Field::Genre, "gnre"}, {Field::Comment, "dscp"}, {Field::Copyright, "cprt"}};
    for (const auto& [field, key] : asset) CHECK(no_asset.build({FieldEdit{field, "x"}}).boxes == mb::asset_text(key, "und", "x").bytes);
    CHECK(no_asset.build({FieldEdit{Field::Album, "x"}}).boxes == mb::asset_albm("und", "x", std::nullopt).bytes);
    CHECK(no_asset.build({FieldEdit{Field::Date, "1999"}}).boxes == mb::asset_yrrc(1999).bytes);
    CHECK(status_of([&] { no_asset.build({FieldEdit{Field::Date, "1999-01-01"}}); }) == AG4_VALUE_NOT_REPRESENTABLE);
    for (const Field f : {Field::Track, Field::Disc, Field::AlbumArtist, Field::Lyrics, Field::Rating, Field::Bpm}) {
        CHECK(status_of([&] { mp4_check_user_field(kQt, f, nullptr); }) == AG4_UNSUPPORTED);
        CHECK(status_of([&] { mp4_check_user_field(kAsset, f, nullptr); }) == (f == Field::Track ? AG4_OK : AG4_UNSUPPORTED));   // behind the title of albm
    }
    CHECK(status_of([&] { mp4_check_user_field(kAsset, Field::Composer, nullptr); }) == AG4_UNSUPPORTED);
    // the name that is there keeps the field; with both, the first one
    const Run prf(kQt, item("prf", "Old"));
    CHECK(prf.build({FieldEdit{Field::Artist, "New"}}).boxes == item("prf", "New"));
    const Run both(kQt, mb::cat({item("prf", "Old"), item("nam", "T"), item("ART", "Old")}));
    const Mp4UserDataBuilt b = both.build({FieldEdit{Field::Artist, "New"}});
    CHECK(b.boxes == mb::cat({item("nam", "T"), item("ART", "New")}));
    CHECK(contains(b.infos, "\xC2\xA9prf"));
    CHECK(both.build({FieldEdit{Field::Artist, std::nullopt}}).boxes == item("nam", "T"));
    CHECK(both.build({FieldEdit{Field::Artist, std::nullopt}, FieldEdit{Field::Title, std::nullopt}}).boxes.empty());
    // an item a field change took cannot be changed by its ID, and its removal is done already
    CHECK(status_of([&] { both.build({FieldEdit{Field::Artist, "New"}, by_id(ItemOp::ReplaceText, 1, "x")}); }) == AG4_UNSUPPORTED);
    CHECK(status_of([&] { both.build({FieldEdit{Field::Artist, "New"}, by_id(ItemOp::Remove, 1)}); }) == AG4_OK);
}
