// SPDX-License-Identifier: LGPL-2.1-or-later
// Step 8a, Task 2: the ilst codec.  The expected bytes come from tools/check/mp4_reference.py (tests/data/mp4_write/vectors.txt), checked there against mutagen,
// ffprobe and FFmpeg; the rest is put together by the MP4 builder.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/mp4_box.hpp"
#include "images/image_info.hpp"
#include "support/mp4_builder.hpp"
#include "support/mp4_vectors.hpp"
#include "tags/mp4_ilst_write.hpp"
#include "tags/mp4_meta.hpp"

#include <algorithm>

using namespace ag4;
namespace mb = testsupport::mp4b;
namespace mv = testsupport::mp4v;
using mb::Bytes;

namespace {

// An ilst box alone in a source, read by the reader; the items get the IDs 1, 2, ...
struct List {
    Bytes bytes;
    MemorySource src;   // a view of `bytes`
    std::optional<TagInstance> tag;
    List(const List&) = delete;
    List& operator=(const List&) = delete;
    explicit List(const std::optional<Bytes>& box) : bytes(box.value_or(Bytes{})), src(bytes) {
        if (!box) return;
        const Limits limits;
        Budget budget(limits);
        const Mp4Walk walk = walk_boxes(src, {0, src.size()}, mp4_type("meta"), 1, limits, budget);
        REQUIRE(walk.boxes.size() == 1);
        Diagnostics d;
        tag = read_mp4_ilst(src, walk.boxes[0], TextFallback::Windows1252, limits, budget, d).tag;
        uint64_t id = 0;
        for (Item& i : tag->items) i.id = ++id;
    }
    const TagInstance* get() const { return tag ? &*tag : nullptr; }
    Mp4IlstBuilt build(const std::vector<TagChange>& changes, const Limits& limits = {}) const { return build_mp4_ilst(get(), src, changes, limits); }
};

ItemChange item(ItemOp op, uint64_t target, std::string text = {}, std::string key = {}, Bytes bytes = {}) {
    ItemChange c;
    c.op = op;
    c.target = target;
    c.text = std::move(text);
    c.key = std::move(key);
    c.bytes = std::move(bytes);
    return c;
}

// What ag4_add_picture makes of an image for an ilst: a front cover, the format by the bytes.
ItemChange picture(uint64_t target, Bytes bytes) {
    ItemChange c = item(ItemOp::AddPicture, target, {}, "covr", std::move(bytes));
    c.picture.type = PictureType::FrontCover;
    c.picture.format = image_info(c.bytes).format;
    return c;
}

ag4_status status_of(const std::string& name) {
    if (name == "AG4_INVALID_ARGUMENT") return AG4_INVALID_ARGUMENT;
    if (name == "AG4_UNSUPPORTED") return AG4_UNSUPPORTED;
    if (name == "AG4_VALUE_NOT_REPRESENTABLE") return AG4_VALUE_NOT_REPRESENTABLE;
    if (name == "AG4_NOT_FOUND") return AG4_NOT_FOUND;
    FAIL("a status the tests do not know: " << name);
    return AG4_INTERNAL;
}

template <class F>
ag4_status status_of_call(F&& f) {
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

// The bytes of a list of these items.
Bytes list_of(std::initializer_list<Bytes> items) { return mb::box("ilst", mb::cat(items)); }
Bytes data_atom(uint32_t type, const Bytes& value) { return mb::box("data", mb::cat({mb::u32(type), mb::u32(0), value})); }

}  // namespace

TEST_CASE("mp4 ilst write: every codec case of the reference, byte for byte", "[mp4-write][codec]") {
    size_t run = 0;
    for (const mv::IlstCase& c : mv::vectors().lists) {
        // which tag is changed is the planner's: a removal, and a call without a tag, are not seen by the codec
        bool plain = true;
        for (size_t i = 0; i < c.calls.size(); ++i) {
            if (c.calls[i].op == "remove") plain = false;
            if (c.calls[i].op == "add" && (i > 0 || c.old)) plain = false;
        }
        if (!plain) continue;
        ++run;
        INFO(c.name);
        const List list(c.old);
        std::vector<TagChange> changes;
        uint64_t next = list.tag ? list.tag->items.size() : 0;   // the reference counts the values on
        const ag4_status status = status_of_call([&] {
            for (const mv::Call& call : c.calls) {
                if (call.op == "field") changes.push_back(FieldEdit{static_cast<Field>(call.field), call.text});
                else if (call.op == "append") changes.push_back(item(ItemOp::AppendText, call.index + 1, *call.text));
                else if (call.op == "replace") changes.push_back(item(ItemOp::ReplaceText, call.index + 1, *call.text));
                else if (call.op == "remove_item") changes.push_back(item(ItemOp::Remove, call.index + 1));
                else if (call.op == "add_picture") changes.push_back(picture(++next, call.bytes));
                else if (call.op != "add") changes.push_back(item(call.op == "set" ? ItemOp::SetText : ItemOp::SetBytes, ++next, call.text.value_or(""), call.key, call.bytes));
            }
            const Mp4IlstBuilt b = list.build(changes);
            CHECK(mb::hex_of(b.box) == mb::hex_of(c.ilst));
            const auto told = [&](const char* code) { return std::find(c.messages.begin(), c.messages.end(), code) != c.messages.end(); };
            CHECK(b.unchanged == told("info:unchanged"));
            CHECK(b.gapless_changed == told("warning:gapless"));
            CHECK(contains(b.warnings, "iTunSMPB") == told("warning:gapless"));
            CHECK(contains(b.warnings, "further values") == (told("warning:further-values") && !b.unchanged));
            CHECK(contains(b.infos, "\xC2\xA9" "com was removed") == told("info:composer-com"));
            CHECK(contains(b.infos, "\xC2\xA9" "enc was removed") == told("info:encoder-enc"));
            CHECK(contains(b.infos, "gnre was removed") == told("info:genre-gnre"));
            CHECK(contains(b.infos, "held no value") == told("info:hollow-item"));
            CHECK(contains(b.warnings, "no pair of numbers") == told("warning:pair-unreadable"));
            if (!b.box.empty()) {   // what was written reads back as the replay of the calls says
                const List again(b.box);
                const std::vector<Mp4LiveItem> live = mp4_live_items(list.get(), changes, [&]() -> const ByteSource& { return list.src; });
                REQUIRE(live.size() == again.tag->items.size());
                for (size_t i = 0; i < live.size(); ++i) {
                    CHECK(live[i].key == again.tag->items[i].key);
                    CHECK(live[i].kind == again.tag->items[i].kind);
                }
                CHECK_FALSE(again.tag->damaged);
            }
        });
        // a number behind a removal of the same set (AG4_NOT_FOUND) is the API's: the codec takes it for a fault of the caller
        const ag4_status expected = c.refusal.empty() ? AG4_OK : c.refusal == "AG4_NOT_FOUND" ? AG4_INTERNAL : status_of(c.refusal);
        CHECK(status == expected);
    }
    CHECK(run > 100);
}

TEST_CASE("mp4 ilst write: the second of three covers and values changes alone", "[mp4-write][codec]") {   // Review Focus 5
    const Bytes a = data_atom(1, mb::text("One")), b = data_atom(1, mb::text("Two")), c = data_atom(1, mb::text("Three"));
    const Bytes covers = mb::box("covr", mb::cat({data_atom(13, mb::text("jpeg one")), data_atom(14, mb::text("png two"))}));
    const List list(list_of({mb::box(mb::cc("ART"), mb::cat({a, b, c})), covers}));
    const Mp4IlstBuilt r = list.build({item(ItemOp::ReplaceText, 2, "Zwei")});
    CHECK(r.box == list_of({mb::box(mb::cc("ART"), mb::cat({a, data_atom(1, mb::text("Zwei")), c})), covers}));
    const Mp4IlstBuilt gone = list.build({item(ItemOp::Remove, 4)});
    CHECK(gone.box == list_of({mb::box(mb::cc("ART"), mb::cat({a, b, c})), mb::box("covr", data_atom(14, mb::text("png two")))}));
    CHECK(status_of_call([&] { list.build({item(ItemOp::ReplaceText, 4, "text")}); }) == AG4_UNSUPPORTED);
    CHECK(status_of_call([&] { list.build({item(ItemOp::SetText, 9, "text", "covr")}); }) == AG4_UNSUPPORTED);
}

TEST_CASE("mp4 ilst write: an item without a value, foreign boxes and boxes with a 64-bit size keep their bytes", "[mp4-write][codec]") {
    const Bytes half = mb::box("----", mb::full_box("mean", 0, 0, mb::text("com.x")));           // no name: opaque
    const Bytes empty = mb::box("abcd", {});                                                     // no data atom
    const Bytes large = mb::large_box(mb::cc("alb"), mb::large_box("data", mb::cat({mb::u32(1), mb::u32(0), mb::text("Album")})));
    const Bytes title = mb::box(mb::cc("nam"), data_atom(1, mb::text("Old")));
    const List list(mb::large_box("ilst", mb::cat({half, empty, mb::box("free", mb::zeros(3)), large, title})));
    REQUIRE(list.tag->items.size() == 4);
    const Bytes fresh = mb::box(mb::cc("nam"), data_atom(1, mb::text("New")));
    CHECK(list.build({FieldEdit{Field::Title, "New"}}).box == mb::large_box("ilst", mb::cat({half, empty, mb::box("free", mb::zeros(3)), large, fresh})));
    // the form of the boxes stays with a new value; the item without a value goes by its ID, and takes a value by its key
    const Bytes large_new = mb::large_box(mb::cc("alb"), mb::large_box("data", mb::cat({mb::u32(1), mb::u32(0), mb::text("Neu")})));
    CHECK(list.build({FieldEdit{Field::Album, "Neu"}, item(ItemOp::Remove, 1), item(ItemOp::SetBytes, 9, "", "abcd", mb::text("x"))}).box ==
          mb::large_box("ilst", mb::cat({mb::box("abcd", data_atom(0, mb::text("x"))), mb::box("free", mb::zeros(3)), large_new, title})));
    CHECK(status_of_call([&] { list.build({item(ItemOp::ReplaceText, 1, "x")}); }) == AG4_UNSUPPORTED);
    CHECK(status_of_call([&] { list.build({item(ItemOp::AppendText, 2, "x")}); }) == AG4_UNSUPPORTED);
}

TEST_CASE("mp4 ilst write: later calls reach what earlier calls of the set made", "[mp4-write][codec]") {
    const List none(std::nullopt);
    const auto one = [&](const std::vector<TagChange>& c) { return mb::hex_of(none.build(c).box); };
    const std::string b = mb::hex_of(list_of({mb::box(mb::cc("alb"), data_atom(1, mb::text("b")))}));
    CHECK(one({item(ItemOp::SetText, 7, "a", "\xC2\xA9" "alb"), item(ItemOp::ReplaceText, 7, "b")}) == b);
    CHECK(one({FieldEdit{Field::Album, "a"}, item(ItemOp::SetText, 7, "b", "0xA9616C62")}) == b);   // the hexadecimal form of the same key
    CHECK(none.build({item(ItemOp::SetText, 7, "a", "aART"), item(ItemOp::Remove, 7)}).box.empty());
    ItemChange added = item(ItemOp::AddPicture, 8);
    added.withdrawn = true;
    CHECK(none.build({added}).box.empty());
    CHECK(status_of_call([&] { none.build({ResolvedBatch{}}); }) == AG4_INTERNAL);
}

TEST_CASE("mp4 ilst write: the limits and the damaged list", "[mp4-write][codec]") {
    const List list(list_of({mb::box(mb::cc("nam"), data_atom(1, mb::text("Old")))}));
    Limits limits;
    limits.max_items_per_tag = 1;
    CHECK(status_of_call([&] { list.build({FieldEdit{Field::Title, "New"}}, limits); }) == AG4_OK);
    CHECK(status_of_call([&] { list.build({FieldEdit{Field::Album, "New"}}, limits); }) == AG4_LIMIT_EXCEEDED);
    limits = {};
    limits.max_tag_size = 60;
    CHECK(status_of_call([&] { list.build({FieldEdit{Field::Title, std::string(100, 'x')}}, limits); }) == AG4_LIMIT_EXCEEDED);
    const List damaged(mb::box("ilst", mb::cat({mb::u32(400), mb::text("abcd")})));
    REQUIRE(damaged.tag->damaged);
    CHECK(status_of_call([&] { damaged.build({FieldEdit{Field::Title, "New"}}); }) == AG4_UNSUPPORTED);
    CHECK(status_of_call([&] { (void)mp4_live_items(damaged.get(), {FieldEdit{Field::Title, "New"}}, [&]() -> const ByteSource& { return damaged.src; }); }) == AG4_UNSUPPORTED);
}

TEST_CASE("mp4 ilst write: what a call can check before the save", "[mp4-write][codec]") {
    const auto text = [](const char* key, const char* value) { return status_of_call([&] { mp4_check_text(key, value); }); };
    CHECK(text("trkn", "3/12") == AG4_OK);
    CHECK(text("trkn", "65536") == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(text("trkn", "1/2/3") == AG4_INVALID_ARGUMENT);
    CHECK(text("tmpo", "abc") == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(text("tmpo", "70000") == AG4_OK);   // an item in the file can be wider: seen at the save
    CHECK(text("plID", "9223372036854775807") == AG4_OK);
    CHECK(text("plID", "9223372036854775808") == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(text("plID", "-9223372036854775808") == AG4_OK);
    CHECK(text("abcd", "anything") == AG4_OK);
    CHECK(text("free", "x") == AG4_INVALID_ARGUMENT);
    const auto field = [](Field f, const std::string& value) { return status_of_call([&] { mp4_check_field(f, &value); }); };
    CHECK(field(Field::Rating, "1") == AG4_UNSUPPORTED);
    CHECK(field(Field::Compilation, "2") == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(field(Field::TrackTotal, "1/2") == AG4_INVALID_ARGUMENT);
    CHECK(field(Field::Track, "5/") == AG4_OK);
    CHECK(field(Field::Bpm, "fast") == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status_of_call([&] { mp4_check_field(Field::Rating, nullptr); }) == AG4_UNSUPPORTED);
    CHECK(mp4_shown_key("0xa96e616d") == "\xC2\xA9nam");
    CHECK(mp4_shown_key("0x00000001") == "0x00000001");
}
