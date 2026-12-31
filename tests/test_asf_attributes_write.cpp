// SPDX-License-Identifier: LGPL-2.1-or-later
// Step 10, Task 2: the bytes of the four attribute objects of ASF files after a list of changes (G7 to G13).  The expected objects are put together by the ASF
// builder; the values of every type and the byte identity over many cases are in the vectors of test_asf_save.cpp.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "formats/asf_object.hpp"
#include "support/asf_builder.hpp"
#include "tags/asf_attributes_write.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

using namespace ag4;
namespace ab = testsupport::asfb;
using ab::Bytes;
using Which = AsfAttributeObject;

namespace {

// An object read by the reader; the items get the IDs 1, 2, ...
struct Object {
    Which which;
    Bytes bytes;
    MemorySource src;
    AsfLanguages languages;
    TagInstance tag;
    Object(const Object&) = delete;
    Object& operator=(const Object&) = delete;
    Object(Which w, Bytes b, std::vector<std::string> names = {}) : which(w), bytes(std::move(b)), src(bytes), languages{std::move(names), true} {
        const Limits limits;
        Budget budget(limits);
        Diagnostics d;
        tag = read_asf_attributes(which, std::span<const std::byte>(bytes).subspan(24), 0, languages.names, limits, budget, d).tag;
        uint64_t id = 0;
        for (Item& i : tag.items) i.id = ++id;
    }
    AsfBuilt build(const std::vector<TagChange>& changes, const Limits& limits = {}) { return build_asf_attributes(which, &tag, src, changes, languages, limits); }
};

AsfBuilt made(Which which, const std::vector<TagChange>& changes, AsfLanguages languages = {}) {
    const Bytes none;
    const MemorySource src(none);
    return build_asf_attributes(which, nullptr, src, changes, languages, {});
}

uint64_t next_id() {   // every call of the API has a provisional ID of its own
    static uint64_t last = 1000;
    return ++last;
}

ItemChange item(ItemOp op, uint64_t target, std::string key, std::string text = {}, std::string language = {}) {
    ItemChange c;
    c.op = op;
    c.target = target;
    c.key = std::move(key);
    c.text = std::move(text);
    c.language = std::move(language);
    return c;
}
ItemChange set(std::string key, std::string text, uint64_t id = next_id(), std::string language = {}) { return item(ItemOp::SetText, id, std::move(key), std::move(text), std::move(language)); }
ItemChange bytes_set(std::string key, Bytes value, uint64_t id = next_id()) {
    ItemChange c = item(ItemOp::SetBytes, id, std::move(key));
    c.bytes = std::move(value);
    return c;
}
ItemChange picture(uint64_t id, Bytes image) {
    ItemChange c = item(ItemOp::AddPicture, id, "WM/Picture");
    c.bytes = std::move(image);
    c.picture.type = PictureType::FrontCover;
    c.picture.mime = "image/png";
    c.description = "front";
    return c;
}

template <class F>
ag4_status status_of(const F& f) {
    try {
        f();
    } catch (const Failure& e) {
        return e.status();
    }
    return AG4_OK;
}

ab::Attr in(ab::Attr a, uint16_t stream, uint16_t language) {
    a.stream = stream;
    a.language = language;
    return a;
}

}  // namespace

TEST_CASE("the types of new attributes follow Microsoft's list", "[asf-write][codec]") {
    CHECK(made(Which::Extended, {set("IsVBR", "1"), set("WM/SharedUserRating", "99"), set("WM/EncodingTime", "5"), set("Mood", "calm")}).object ==
          ab::extended_content({ab::bool_attr("IsVBR", true), ab::dword_attr("WM/SharedUserRating", 99), ab::qword_attr("WM/EncodingTime", 5), ab::string_attr("Mood", "calm")}));
    CHECK(made(Which::Metadata, {set("IsVBR", "1")}).object == ab::metadata({ab::bool_attr("IsVBR", true)}));
    const std::string id = "D1607DBC-E323-4BE2-86A1-48A42A28441E";
    CHECK(made(Which::Library, {set("WM/MediaClassPrimaryID", id)}).object == ab::metadata_library({ab::guid_attr("WM/MediaClassPrimaryID", id)}));
    CHECK(made(Which::Extended, {set("WM/MediaClassPrimaryID", id)}).object == ab::extended_content({ab::string_attr("WM/MediaClassPrimaryID", id)}));
    CHECK(made(Which::Content, {set("Rating", "good"), set("Title", "\xC3\xA4\xF0\x9F\x98\x80")}).object == ab::content_description("\xC3\xA4\xF0\x9F\x98\x80", "", "", "", "good"));
}

TEST_CASE("an attribute keeps its type and its width", "[asf-write][codec]") {
    Object o(Which::Extended, ab::extended_content({ab::word_attr("W", 7), ab::dword_attr("WM/Genre", 1), ab::bool_attr("IsVBR", false), ab::string_attr("WM/SharedUserRating", "x"),
                                                    ab::guid_attr("G", "D1607DBC-E323-4BE2-86A1-48A42A28441E"), ab::bytes_attr("B", ab::wstr("b"))}));
    CHECK(o.build({set("W", "65535"), set("WM/Genre", "4294967295"), set("IsVBR", "1"), set("WM/SharedUserRating", "text"), set("G", "d1607dbc-e323-4be2-86a1-48a42a28441f")}).object ==
          ab::extended_content({ab::word_attr("W", 65535), ab::dword_attr("WM/Genre", 0xFFFFFFFF), ab::bool_attr("IsVBR", true), ab::string_attr("WM/SharedUserRating", "text"),
                                ab::guid_attr("G", "D1607DBC-E323-4BE2-86A1-48A42A28441F"), ab::bytes_attr("B", ab::wstr("b"))}));
    for (const auto& [key, value] : std::vector<std::pair<std::string, std::string>>{
             {"W", "65536"}, {"W", ""}, {"W", "-1"}, {"W", "1x"}, {"WM/Genre", "4294967296"}, {"WM/Genre", "99999999999999999999999"}, {"IsVBR", "2"}, {"G", "x"}, {"B", "x"}, {"WM/Picture", "x"}}) {
        INFO(key << " " << value);
        CHECK(status_of([&] { (void)o.build({set(key, value)}); }) == AG4_VALUE_NOT_REPRESENTABLE);
    }
    CHECK(status_of([&] { (void)o.build({set("New", "\xEF\xBB\xBFx")}); }) == AG4_VALUE_NOT_REPRESENTABLE);   // it would read back without its first character
    CHECK(o.build({bytes_set("W", ab::wstr("raw"))}).object.size() == o.bytes.size() + 6);
}

TEST_CASE("only the Metadata Library holds a value above 65,535 bytes", "[asf-write][codec]") {
    CHECK(made(Which::Extended, {bytes_set("A", Bytes(65535))}).object.size() == 24 + 2 + 2 + 4 + 4 + 65535);
    for (const Which w : {Which::Extended, Which::Metadata}) CHECK(status_of([&] { (void)made(w, {bytes_set("A", Bytes(65536))}); }) == AG4_VALUE_TOO_LARGE);
    CHECK(status_of([&] { (void)made(Which::Metadata, {picture(5, Bytes(65500))}); }) == AG4_VALUE_TOO_LARGE);
    CHECK(status_of([&] { (void)made(Which::Content, {set("Title", std::string(32767, 'x'))}); }) == AG4_VALUE_TOO_LARGE);
    CHECK(made(Which::Library, {bytes_set("A", Bytes(65536))}).object == ab::metadata_library({ab::bytes_attr("A", Bytes(65536))}));
    CHECK(status_of([&] { (void)made(Which::Library, {bytes_set("A", Bytes(5000))}, {}); }) == AG4_OK);
    Limits small;
    small.max_tag_size = 4000;
    Object o(Which::Library, ab::metadata_library({ab::string_attr("A", "x")}));
    CHECK(status_of([&] { (void)o.build({bytes_set("B", Bytes(5000))}, small); }) == AG4_LIMIT_EXCEEDED);
}

TEST_CASE("a key means the attribute of the whole file, and a language its own", "[asf-write][codec]") {
    Object m(Which::Metadata, ab::metadata({in(ab::string_attr("Same", "stream"), 1, 0), ab::string_attr("Same", "file")}));
    CHECK(m.build({set("Same", "new")}).object == ab::metadata({in(ab::string_attr("Same", "stream"), 1, 0), ab::string_attr("Same", "new")}));
    CHECK(m.build({item(ItemOp::ReplaceText, 1, "", "new")}).object == ab::metadata({in(ab::string_attr("Same", "new"), 1, 0), ab::string_attr("Same", "file")}));
    CHECK(status_of([&] { (void)m.build({set("Same", "new", 100, "en")}); }) == AG4_INVALID_ARGUMENT);

    Object l(Which::Library, ab::metadata_library({in(ab::string_attr("K", "e"), 0, 0), in(ab::string_attr("K", "d"), 0, 1)}), {"en-us", "de"});
    CHECK(l.build({set("K", "x", 100, "DE")}).object == ab::metadata_library({in(ab::string_attr("K", "e"), 0, 0), in(ab::string_attr("K", "x"), 0, 1)}));
    CHECK(l.languages.names.size() == 2);
    CHECK(l.build({set("K", "x", 100, "fr"), item(ItemOp::Remove, 100, "")}).unchanged);
    CHECK(l.languages.names.size() == 2);   // the attribute that brought it went again
    CHECK(l.build({set("K", "x", 100, "fr")}).object ==
          ab::metadata_library({in(ab::string_attr("K", "e"), 0, 0), in(ab::string_attr("K", "d"), 0, 1), in(ab::string_attr("K", "x"), 0, 2)}));
    CHECK(l.languages.names == std::vector<std::string>{"en-us", "de", "fr"});
    CHECK(status_of([&] { (void)l.build({set("K", "x", 100, std::string(127, 'a'))}); }) == AG4_VALUE_TOO_LARGE);
    CHECK(status_of([&] { (void)made(Which::Library, {set("K", "x", 100, "en")}); }) == AG4_UNSUPPORTED);   // without a list the first entry would become the language of every other attribute
}

TEST_CASE("the items of a set are reached by their IDs", "[asf-write][codec]") {
    Object o(Which::Library, ab::metadata_library({ab::string_attr("A", "1"), ab::string_attr("B", "2"), ab::string_attr("A", "3")}));
    const AsfBuilt b = o.build({set("A", "x", 50), item(ItemOp::AppendText, 50, "", "y"), item(ItemOp::AppendText, 1, "", "z"), item(ItemOp::Remove, 2, "")});
    CHECK(b.object == ab::metadata_library({ab::string_attr("A", "x"), ab::string_attr("A", "3"), ab::string_attr("A", "y"), ab::string_attr("A", "z")}));
    CHECK(b.warnings.size() == 1);   // a second value of A stays
    CHECK(o.build({set("A", "1")}).unchanged);
    CHECK(o.build({item(ItemOp::Remove, 1, ""), item(ItemOp::Remove, 2, ""), item(ItemOp::Remove, 3, "")}).object.empty());
    ItemChange gone = picture(60, Bytes(9));
    gone.withdrawn = true;
    CHECK(o.build({gone, bytes_set("WM/Picture", Bytes(3), 60)}).unchanged);
    CHECK(o.build({picture(60, Bytes(9)), item(ItemOp::Remove, 60, "")}).unchanged);
    CHECK(o.build({picture(60, Bytes(9))}).object == ab::metadata_library({ab::string_attr("A", "1"), ab::string_attr("B", "2"), ab::string_attr("A", "3"),
                                                                           ab::bytes_attr("WM/Picture", ab::picture_value(3, "image/png", "front", Bytes(9)))}));
    // a field change takes the further values; a text call cannot change one of them then
    Object e(Which::Extended, ab::extended_content({ab::string_attr("WM/AlbumTitle", "1"), ab::string_attr("WM/AlbumTitle", "2")}));
    const TagChange album = FieldEdit{Field::Album, "x"};
    CHECK(e.build({album}).object == ab::extended_content({ab::string_attr("WM/AlbumTitle", "x")}));
    CHECK(e.build({album}).infos.size() == 1);
    CHECK(status_of([&] { (void)e.build({album, item(ItemOp::ReplaceText, 2, "", "y")}); }) == AG4_UNSUPPORTED);
    CHECK(e.build({album, item(ItemOp::Remove, 2, "")}).object == ab::extended_content({ab::string_attr("WM/AlbumTitle", "x")}));
    CHECK(e.build({item(ItemOp::AppendText, 1, "", "3")}).infos.size() == 1);   // many programs read the first one only
}

TEST_CASE("names that belong together", "[asf-write][codec]") {
    Object o(Which::Extended, ab::extended_content({ab::dword_attr("WM/Track", 2), ab::string_attr("WM/GenreID", "(17)")}));
    const AsfBuilt b = o.build({FieldEdit{Field::TrackTotal, "12"}, FieldEdit{Field::Genre, "Jazz"}});
    CHECK(b.object == ab::extended_content({ab::string_attr("WM/TrackNumber", "3/12"), ab::string_attr("WM/Genre", "Jazz")}));   // WM/Track counts from 0
    CHECK(b.infos.size() == 2);
    CHECK(o.build({FieldEdit{Field::Track, std::nullopt}, FieldEdit{Field::Genre, std::nullopt}}).object.empty());
    CHECK(o.build({FieldEdit{Field::Year, "1999"}, FieldEdit{Field::Date, "2001-02-03"}, FieldEdit{Field::Genre, std::nullopt}, FieldEdit{Field::Track, std::nullopt}}).object ==
          ab::extended_content({ab::string_attr("WM/Year", "2001-02-03")}));
    CHECK(status_of([&] { (void)o.build({FieldEdit{Field::Track, "1/2/3"}}); }) == AG4_INVALID_ARGUMENT);
    CHECK(status_of([&] { (void)o.build({FieldEdit{Field::Compilation, "2"}}); }) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status_of([&] { asf_check_field(Which::Content, Field::Album, nullptr); }) == AG4_UNSUPPORTED);
    Object n(Which::Extended, ab::extended_content({ab::dword_attr("WM/TrackNumber", 2)}));
    CHECK(n.build({FieldEdit{Field::Track, "5"}}).object == ab::extended_content({ab::dword_attr("WM/TrackNumber", 5)}));
    CHECK(n.build({FieldEdit{Field::TrackTotal, "5"}}).object == ab::extended_content({ab::string_attr("WM/TrackNumber", "2/5")}));
    Object raw(Which::Extended, ab::extended_content({ab::bytes_attr("WM/TrackNumber", Bytes(3))}));
    CHECK(status_of([&] { (void)raw.build({FieldEdit{Field::Track, "5"}}); }) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(status_of([&] { (void)raw.build({FieldEdit{Field::Track, "5/6"}}); }) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(raw.build({FieldEdit{Field::Track, std::nullopt}}).object.empty());
}

TEST_CASE("bytes that are no attribute stay, a damaged object is not changed", "[asf-write][codec]") {
    Bytes with_tail = ab::extended_content({ab::string_attr("A", "1")});
    with_tail.resize(with_tail.size() + 5, std::byte{0x55});
    Object o(Which::Extended, with_tail);
    Bytes expected = ab::extended_content({ab::string_attr("A", "2")});
    expected.resize(expected.size() + 5, std::byte{0x55});
    expected[16] = static_cast<std::byte>(expected.size());
    CHECK(o.build({set("A", "2")}).object == expected);

    Object bad(Which::Extended, ab::object(ab::id::kExtendedContentDescription, Bytes(3, std::byte{1})));
    REQUIRE(bad.tag.damaged);
    CHECK(status_of([&] { (void)bad.build({set("A", "2")}); }) == AG4_UNSUPPORTED);
}
