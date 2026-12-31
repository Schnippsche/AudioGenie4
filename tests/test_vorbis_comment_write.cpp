// SPDX-License-Identifier: LGPL-2.1-or-later
// M4 Task 1: the Vorbis comment serializer.  Golden bytes are written from RFC 9639 8.6; the read-back goes through the reader of a whole FLAC file.
#include "catch2/catch_amalgamated.hpp"

#include "session/edit_set.hpp"
#include "support/flac_write_checks.hpp"
#include "tags/vorbis_comment_write.hpp"

#include <string>

using namespace ag4;
using namespace flacwrite;

namespace {

Bytes le32(uint32_t v) { return {std::byte(v & 0xFF), std::byte((v >> 8) & 0xFF), std::byte((v >> 16) & 0xFF), std::byte(v >> 24)}; }
Bytes text(const std::string& s) {
    Bytes b;
    for (char c : s) b.push_back(std::byte(static_cast<unsigned char>(c)));
    return b;
}
Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const Bytes& p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}

EditSet set(Field f, const std::string& v) {
    EditSet e;
    e.set(f, v);
    return e;
}

}  // namespace

TEST_CASE("vorbis_names: canonical name first, then the aliases of the read map", "[vorbisw]") {
    CHECK(vorbis_names(Field::Title) == std::vector<std::string>{"TITLE"});
    CHECK(vorbis_names(Field::Year) == std::vector<std::string>{"DATE", "YEAR"});
    CHECK(vorbis_names(Field::Date) == std::vector<std::string>{"DATE", "YEAR"});
    CHECK(vorbis_names(Field::AlbumArtist) == std::vector<std::string>{"ALBUMARTIST", "ALBUM ARTIST"});
    CHECK(vorbis_names(Field::TrackTotal) == std::vector<std::string>{"TRACKTOTAL", "TOTALTRACKS"});
    CHECK(vorbis_names(Field::Encoder) == std::vector<std::string>{"ENCODERSETTINGS", "ENCODEDBY", "ENCODER"});
    CHECK(vorbis_names(Field::Rating) == std::vector<std::string>{"RATING"});
    CHECK(vorbis_names(Field::None).empty());
}

TEST_CASE("a file without a comment: the new block has the vendor AudioGenie4 and the field (golden)", "[vorbisw]") {
    Flac f(flac_stream({}));   // STREAMINFO and frames only
    const MemorySource src = f.source();
    const VorbisCommentBuilt b = build_vorbis_comment(nullptr, src, set(Field::Title, "Hi"));
    const std::string vendor = "AudioGenie4 " + std::to_string(ag4_version() / 10000) + "." + std::to_string(ag4_version() / 100 % 100) + "." +
                               std::to_string(ag4_version() % 100);
    CHECK(b.body == cat({le32(static_cast<uint32_t>(vendor.size())), text(vendor), le32(1), le32(8), text("TITLE=Hi")}));
}

TEST_CASE("an existing comment: the vendor stays, an unknown field keeps its place and its case, the edited field is replaced where it stands", "[vorbisw]") {
    Flac f(flac_stream({fb::vorbis_comment("reference libFLAC 1.4.3 20230623", {"Artist=Old", "x-custom=keep", "TITLE=Old"})}));
    const MemorySource src = f.source();
    const VorbisCommentBuilt b = build_vorbis_comment(f.vorbis_tag(), src, set(Field::Artist, "New"));
    const std::string vendor = "reference libFLAC 1.4.3 20230623";
    CHECK(b.body == cat({le32(static_cast<uint32_t>(vendor.size())), text(vendor), le32(3), le32(10), text("ARTIST=New"), le32(13),
                         text("x-custom=keep"), le32(9), text("TITLE=Old")}));
}

TEST_CASE("aliases are replaced: YEAR with an edit of Year gives DATE once, the others of the set are dropped", "[vorbisw]") {
    Flac f(flac_stream({fb::vorbis_comment("v", {"YEAR=1999", "TITLE=T", "DATE=2001"})}));
    const MemorySource src = f.source();
    const VorbisCommentBuilt b = build_vorbis_comment(f.vorbis_tag(), src, set(Field::Year, "2020"));
    CHECK(b.body == cat({le32(1), text("v"), le32(2), le32(9), text("DATE=2020"), le32(7), text("TITLE=T")}));
    CHECK_FALSE(b.infos.empty());
}

TEST_CASE("names that mean different things: an edit changes the entry the field reads and leaves the others there", "[vorbisw]") {
    const auto body = [](std::vector<std::string> fields) {
        Bytes out = cat({le32(1), text("v"), le32(static_cast<uint32_t>(fields.size()))});
        for (const std::string& f : fields) out = cat({out, le32(static_cast<uint32_t>(f.size())), text(f)});
        return out;
    };
    const auto after = [&](const std::vector<std::string>& fields, const EditSet& e) {
        Flac f(flac_stream({fb::vorbis_comment("v", fields)}));
        const MemorySource src = f.source();
        return build_vorbis_comment(f.vorbis_tag(), src, e).body;
    };
    // COMMENT and DESCRIPTION (the Xiph specification: "a short text description of the contents")
    CHECK(after({"DESCRIPTION=d", "COMMENT=c"}, set(Field::Comment, "n")) == body({"DESCRIPTION=d", "COMMENT=n"}));
    CHECK(after({"DESCRIPTION=d", "TITLE=T"}, set(Field::Comment, "n")) == body({"DESCRIPTION=n", "TITLE=T"}));
    CHECK(after({"COMMENT=", "description=d"}, set(Field::Comment, "n")) == body({"COMMENT=", "DESCRIPTION=n"}));   // the field reads the first name that has a value
    CHECK(after({"COMMENT=a", "DESCRIPTION=d", "COMMENT=b"}, set(Field::Comment, "n")) == body({"COMMENT=n", "DESCRIPTION=d"}));
    CHECK(after({"TITLE=T"}, set(Field::Comment, "n")) == body({"TITLE=T", "COMMENT=n"}));
    // the settings, the person and the program
    CHECK(after({"ENCODER=Lavf", "ENCODEDBY=Someone"}, set(Field::Encoder, "n")) == body({"ENCODER=Lavf", "ENCODEDBY=n"}));
    CHECK(after({"ENCODER=Lavf", "ENCODEDBY=Someone", "ENCODERSETTINGS=-V0"}, set(Field::Encoder, "n")) == body({"ENCODER=Lavf", "ENCODEDBY=Someone", "ENCODERSETTINGS=n"}));
    // a removal: the field reads nothing afterwards; an info names what went with it
    EditSet gone;
    gone.remove(Field::Comment);
    Flac f(flac_stream({fb::vorbis_comment("v", {"COMMENT=c", "TITLE=T", "DESCRIPTION=d"})}));
    const MemorySource src = f.source();
    const VorbisCommentBuilt b = build_vorbis_comment(f.vorbis_tag(), src, gone);
    CHECK(b.body == body({"TITLE=T"}));
    REQUIRE(b.infos.size() == 1);
    CHECK(b.infos[0].find("DESCRIPTION") != std::string::npos);
}

TEST_CASE("a removed field drops every field of its set; removing what is not there changes nothing", "[vorbisw]") {
    Flac f(flac_stream({fb::vorbis_comment("v", {"ARTIST=A", "artist=B", "TITLE=T"})}));
    const MemorySource src = f.source();
    EditSet e;
    e.remove(Field::Artist);
    e.remove(Field::Album);
    CHECK(build_vorbis_comment(f.vorbis_tag(), src, e).body == cat({le32(1), text("v"), le32(1), le32(7), text("TITLE=T")}));
}

TEST_CASE("track and total: an edit of the total keeps the number, a number with a slash sets both, the total behind the slash survives an edit of the number", "[vorbisw]") {
    Flac f(flac_stream({fb::vorbis_comment("v", {"TRACKNUMBER=3/12"})}));
    const MemorySource src = f.source();
    CHECK(build_vorbis_comment(f.vorbis_tag(), src, set(Field::TrackTotal, "14")).body ==
          cat({le32(1), text("v"), le32(2), le32(13), text("TRACKNUMBER=3"), le32(13), text("TRACKTOTAL=14")}));
    CHECK(build_vorbis_comment(f.vorbis_tag(), src, set(Field::Track, "5")).body ==
          cat({le32(1), text("v"), le32(2), le32(13), text("TRACKNUMBER=5"), le32(13), text("TRACKTOTAL=12")}));
    CHECK(build_vorbis_comment(f.vorbis_tag(), src, set(Field::Track, "7/9")).body ==
          cat({le32(1), text("v"), le32(2), le32(13), text("TRACKNUMBER=7"), le32(12), text("TRACKTOTAL=9")}));
}

TEST_CASE("Year and Date in one edit set: Date wins", "[vorbisw]") {
    Flac f(flac_stream({fb::vorbis_comment("v", {})}));
    const MemorySource src = f.source();
    EditSet e;
    e.set(Field::Date, "2020-05-03");
    e.set(Field::Year, "1999");
    CHECK(build_vorbis_comment(f.vorbis_tag(), src, e).body == cat({le32(1), text("v"), le32(1), le32(15), text("DATE=2020-05-03")}));
}

TEST_CASE("refusals: Field::None, slashes in a total, a body above 24 bits", "[vorbisw]") {
    Flac f(flac_stream({fb::vorbis_comment("v", {})}));
    const MemorySource src = f.source();
    CHECK(status_of([&] { build_vorbis_comment(f.vorbis_tag(), src, set(Field::None, "x")); }) == AG4_INVALID_ARGUMENT);
    CHECK(status_of([&] { build_vorbis_comment(f.vorbis_tag(), src, set(Field::TrackTotal, "1/2")); }) == AG4_INVALID_ARGUMENT);
    CHECK(status_of([&] { build_vorbis_comment(f.vorbis_tag(), src, set(Field::Track, "1/2/3")); }) == AG4_INVALID_ARGUMENT);
    CHECK(status_of([&] { build_vorbis_comment(f.vorbis_tag(), src, set(Field::Lyrics, std::string(0x1000000, 'x'))); }) == AG4_LIMIT_EXCEEDED);
}

// ---- Task 4 of writing per tag in FLAC: the comment after the changes per tag.  The cases of the comment vectors (`flac_reference.py --vectors-tags`:
// COMMENT_CASES) are written out here by hand; the other cases are computed from the rules P1 to P4, P9, Q3, Q4 and Q11.

#include "core/limits.hpp"
#include "session/tag_edits.hpp"
#include "tags/vorbis_comment.hpp"

namespace {

using Fields = std::vector<std::string>;

// A comment of the reader: the items numbered 1..n (the vendor is item 1, the field with index j has the ID j + 2).
struct Comment {
    Bytes body;
    TagInstance tag;
    MemorySource src;
    explicit Comment(const Bytes& payload) : body(payload), src(body) {
        Diagnostics diagnostics;
        Limits limits;
        Budget budget(limits);
        tag = read_vorbis_comment(body, 0, TextFallback::Windows1252, limits, budget, diagnostics).tag;
        for (size_t i = 0; i < tag.items.size(); ++i) tag.items[i].id = i + 1;
    }
    Comment(const std::string& vendor, const Fields& fields) : Comment(fb::vorbis_comment(vendor, fields).payload) {}
};

// The comment bytes written out from the specification: vendor, count, fields.
Bytes want(const std::string& vendor, const Fields& fields) {
    Bytes b = cat({le32(static_cast<uint32_t>(vendor.size())), text(vendor), le32(static_cast<uint32_t>(fields.size()))});
    for (const std::string& f : fields) {
        const Bytes one = cat({le32(static_cast<uint32_t>(f.size())), text(f)});
        b.insert(b.end(), one.begin(), one.end());
    }
    return b;
}

uint64_t field_id(size_t index) { return index + 2; }
constexpr uint64_t kVendorId = 1;

ItemChange item_set(const std::string& key, const std::string& value, uint64_t target = 0) {
    ItemChange c;
    c.op = ItemOp::SetText;
    c.target = target;
    c.key = key;
    c.text = value;
    return c;
}
ItemChange item_text(ItemOp op, uint64_t target, const std::string& value = {}) {
    ItemChange c;
    c.op = op;
    c.target = target;
    c.text = value;
    return c;
}
ItemChange item_remove(uint64_t target) { return item_text(ItemOp::Remove, target); }
FieldEdit field_set(Field f, const std::string& v) { return FieldEdit{f, v}; }
FieldEdit field_remove(Field f) { return FieldEdit{f, std::nullopt}; }

VorbisCommentBuilt run(const Comment& c, std::vector<TagChange> changes, const Limits& limits = Limits::defaults()) {
    return build_vorbis_comment_changes(&c.tag, c.src, changes, limits);
}
ag4_status status_run(const Comment& c, std::vector<TagChange> changes, const Limits& limits = Limits::defaults()) {
    return status_of([&] { run(c, changes, limits); });
}

}  // namespace

TEST_CASE("vorbis per tag: set_new_key: a key the comment lacks goes at the end as given (Q3)", "[vorbis-write]") {
    const Comment c("v", {"TITLE=a"});
    CHECK(run(c, {item_set("MyKey", "x")}).body == want("v", {"TITLE=a", "MyKey=x"}));
}

TEST_CASE("vorbis per tag: set_existing_case: the first field of the key without regard to case changes and keeps its stored name", "[vorbis-write]") {
    const Comment c("v", {"TITLE=a"});
    CHECK(run(c, {item_set("title", "b")}).body == want("v", {"TITLE=b"}));
    const Comment lower("v", {"Title=a"});
    CHECK(run(lower, {item_set("TITLE", "b")}).body == want("v", {"Title=b"}));
}

TEST_CASE("vorbis per tag: append_behind_last: a new field with the stored name behind the last field of that name", "[vorbis-write]") {
    const Comment c("v", {"ARTIST=a", "TITLE=t", "ARTIST=b"});
    CHECK(run(c, {item_text(ItemOp::AppendText, field_id(0), "c")}).body == want("v", {"ARTIST=a", "TITLE=t", "ARTIST=b", "ARTIST=c"}));
    // without regard to case, and under the stored name of the target
    const Comment mixed("v", {"Artist=a", "TITLE=t", "ARTIST=b", "x=y"});
    CHECK(run(mixed, {item_text(ItemOp::AppendText, field_id(0), "c")}).body == want("v", {"Artist=a", "TITLE=t", "ARTIST=b", "Artist=c", "x=y"}));
}

TEST_CASE("vorbis per tag: replace_vendor: the vendor string gets the text, also the empty one", "[vorbis-write]") {
    const Comment c("v", {"TITLE=a"});
    CHECK(run(c, {item_text(ItemOp::ReplaceText, kVendorId, "")}).body == want("", {"TITLE=a"}));
    CHECK(run(c, {item_text(ItemOp::ReplaceText, kVendorId, "w")}).body == want("w", {"TITLE=a"}));
}

TEST_CASE("vorbis per tag: field_batch: the run of field changes is one batch (the old values are those at its start)", "[vorbis-write]") {
    const Comment c("v", {"TRACKNUMBER=1/9"});
    CHECK(run(c, {field_set(Field::Track, "3"), field_set(Field::TrackTotal, "12")}).body == want("v", {"TRACKNUMBER=3", "TRACKTOTAL=12"}));
}

TEST_CASE("vorbis per tag: field_then_set: a field change, a text call and a field change again", "[vorbis-write]") {
    const Comment c("v", {"TITLE=a"});
    CHECK(run(c, {field_set(Field::Title, "x"), item_set("FOO", "y"), field_set(Field::Title, "z")}).body == want("v", {"TITLE=z", "FOO=y"}));
}

TEST_CASE("vorbis per tag: empty_value: SetText of the empty text writes KEY= (Q11)", "[vorbis-write]") {
    const Comment c("v", {"TITLE=a"});
    CHECK(run(c, {item_set("KEY", "")}).body == want("v", {"TITLE=a", "KEY="}));
    CHECK(run(c, {item_set("TITLE", "")}).body == want("v", {"TITLE="}));
}

TEST_CASE("vorbis per tag: the old values of a later batch are those the earlier changes left (P1)", "[vorbis-write]") {
    // the first batch makes TRACKNUMBER=5 and TRACKTOTAL=9, a SetText changes the number's text to 7/8, the second batch sets only the total
    const Comment c("v", {"TRACKNUMBER=1/9"});
    CHECK(run(c, {field_set(Field::Track, "5"), item_set("TRACKNUMBER", "7/8"), field_set(Field::TrackTotal, "20")}).body ==
          want("v", {"TRACKNUMBER=7", "TRACKTOTAL=20"}));
}

TEST_CASE("vorbis per tag: SetText by target changes that entry whatever its key, and keeps its stored name", "[vorbis-write]") {
    const Comment c("v", {"Title=a", "ARTIST=b"});
    CHECK(run(c, {item_set("ARTIST", "z", field_id(0))}).body == want("v", {"Title=z", "ARTIST=b"}));
}

TEST_CASE("vorbis per tag: a SetText that creates an entry gives it the ID of the call, and later calls reach it by that ID", "[vorbis-write]") {
    const Comment c("v", {"TITLE=a"});
    CHECK(run(c, {item_set("NEW", "1", 100), item_text(ItemOp::ReplaceText, 100, "2")}).body == want("v", {"TITLE=a", "NEW=2"}));
    CHECK(run(c, {item_set("NEW", "1", 100), item_text(ItemOp::AppendText, 100, "2")}).body == want("v", {"TITLE=a", "NEW=1", "NEW=2"}));
    CHECK(run(c, {item_set("NEW", "1", 100), item_remove(100)}).body == want("v", {"TITLE=a"}));
    CHECK(run(c, {item_set("NEW", "1", 100), item_set("other", "3", 100)}).body == want("v", {"TITLE=a", "NEW=3"}));
}

TEST_CASE("vorbis per tag: a new comment (no tag) has the vendor AudioGenie4 and the field as given", "[vorbis-write]") {
    const MemorySource src(std::span<const std::byte>{});
    const VorbisCommentBuilt b = build_vorbis_comment_changes(nullptr, src, {item_set("Title", "Hi")}, Limits::defaults());
    const int32_t v = ag4_version();
    const std::string vendor = "AudioGenie4 " + std::to_string(v / 10000) + "." + std::to_string(v / 100 % 100) + "." + std::to_string(v % 100);
    CHECK(b.body == want(vendor, {"Title=Hi"}));
    CHECK_FALSE(b.unchanged);
}

TEST_CASE("vorbis per tag: Remove takes the entry, and a call on an unknown ID is an internal error", "[vorbis-write]") {
    const Comment c("v", {"A=1", "B=2", "C=3"});
    CHECK(run(c, {item_remove(field_id(1))}).body == want("v", {"A=1", "C=3"}));
    CHECK(run(c, {item_remove(field_id(0)), item_remove(field_id(2))}).body == want("v", {"B=2"}));
    CHECK(status_run(c, {item_remove(999)}) == AG4_INTERNAL);
    CHECK(status_run(c, {item_text(ItemOp::ReplaceText, 999, "x")}) == AG4_INTERNAL);
    CHECK(status_run(c, {item_text(ItemOp::AppendText, 999, "x")}) == AG4_INTERNAL);
    CHECK(status_run(c, {item_remove(field_id(0)), item_text(ItemOp::ReplaceText, field_id(0), "x")}) == AG4_INTERNAL);
}

TEST_CASE("vorbis per tag: P2, a key held by several fields: the first changes, one warning names the others", "[vorbis-write]") {
    const Comment c("v", {"TITLE=a", "title=b", "Title=c", "ARTIST=z"});
    const VorbisCommentBuilt b = run(c, {item_set("TITLE", "x")});
    CHECK(b.body == want("v", {"TITLE=x", "title=b", "Title=c", "ARTIST=z"}));
    REQUIRE(b.warnings.size() == 1);
    CHECK(b.warnings[0] == "the Vorbis comment holds 2 further fields TITLE: only the first was changed");
    // a key held once: no warning
    CHECK(run(c, {item_set("ARTIST", "y")}).warnings.empty());
    // by target: no warning
    CHECK(run(c, {item_set("TITLE", "x", field_id(0))}).warnings.empty());
}

// The vectors cover_* of `flac_reference.py --vectors-tags` (COMMENT_CASES), written out by hand.
TEST_CASE("vorbis per tag: cover_set: METADATA_BLOCK_PICTURE and COVERART are set by key like any field, whatever the value and the kind", "[vorbis-write]") {
    const Comment c("v", {"TITLE=a", "COVERART=QUJD"});
    REQUIRE(c.tag.items[2].kind == ItemKind::Picture);
    CHECK(run(c, {item_set("coverart", "abc"), item_set("METADATA_BLOCK_PICTURE", "x")}).body == want("v", {"TITLE=a", "COVERART=abc", "METADATA_BLOCK_PICTURE=x"}));
}

TEST_CASE("vorbis per tag: cover_append: a further field behind a picture field", "[vorbis-write]") {
    const Comment c("v", {"COVERART=QUJD", "TITLE=a", "METADATA_BLOCK_PICTURE=QUJD"});
    CHECK(run(c, {item_text(ItemOp::AppendText, field_id(0), "REVG"), item_text(ItemOp::AppendText, field_id(2), "abc")}).body ==
          want("v", {"COVERART=QUJD", "COVERART=REVG", "TITLE=a", "METADATA_BLOCK_PICTURE=QUJD", "METADATA_BLOCK_PICTURE=abc"}));
}

TEST_CASE("vorbis per tag: cover_replace: a picture field is replaced by any text", "[vorbis-write]") {
    const Comment c("v", {"COVERART=QUJD", "METADATA_BLOCK_PICTURE=QUJD"});
    CHECK(run(c, {item_text(ItemOp::ReplaceText, field_id(0), "abc"), item_text(ItemOp::ReplaceText, field_id(1), "")}).body ==
          want("v", {"COVERART=abc", "METADATA_BLOCK_PICTURE="}));
}

TEST_CASE("vorbis per tag: cover_removed: a removed COVERART goes alone, the COVERARTMIME of its rank stays and one info says so", "[vorbis-write]") {
    const std::string info = "the field COVERARTMIME of the same rank as the removed COVERART stays: readers pair the two by their rank, so that a later COVERART may be read with "
                             "another media type";
    const Comment c("v", {"COVERART=QUJD", "COVERARTMIME=image/png", "COVERART=REVG", "COVERARTMIME=image/jpeg"});
    const VorbisCommentBuilt first = run(c, {item_remove(field_id(0))});
    CHECK(first.body == want("v", {"COVERARTMIME=image/png", "COVERART=REVG", "COVERARTMIME=image/jpeg"}));
    CHECK(first.infos == std::vector<std::string>{info});
    // two removed pictures, one info
    CHECK(run(c, {item_remove(field_id(0)), item_remove(field_id(2))}).infos == std::vector<std::string>{info});
    // the caller removes the COVERARTMIME of the rank too, in either order: no info
    for (const bool mime_first : {true, false}) {
        const VorbisCommentBuilt both = run(c, {item_remove(field_id(mime_first ? 1 : 0)), item_remove(field_id(mime_first ? 0 : 1))});
        CHECK(both.body == want("v", {"COVERART=REVG", "COVERARTMIME=image/jpeg"}));
        CHECK(both.infos.empty());
    }
    // no COVERARTMIME of the rank: no info
    const Comment none("v", {"COVERART=QUJD", "COVERART=REVG", "COVERARTMIME=image/png"});
    CHECK(run(none, {item_remove(field_id(1))}).infos.empty());
    // a field without "=" is no COVERART of the reader's ranks
    const Comment opaque("v", {"COVERART", "COVERART=QUJD", "COVERARTMIME=image/png"});
    REQUIRE(opaque.tag.items[1].kind == ItemKind::Opaque);
    CHECK(run(opaque, {item_remove(field_id(1))}).infos == std::vector<std::string>{info});
    CHECK(run(opaque, {item_remove(field_id(0))}).infos.empty());
}

TEST_CASE("vorbis per tag: a text call on a field without an equals sign is refused, a Remove is allowed", "[vorbis-write]") {
    const Comment c("v", {"TITLE=a", "no equals sign"});
    REQUIRE(c.tag.items[2].kind == ItemKind::Opaque);
    CHECK(status_run(c, {item_text(ItemOp::ReplaceText, field_id(1), "x")}) == AG4_UNSUPPORTED);
    CHECK(status_run(c, {item_text(ItemOp::AppendText, field_id(1), "x")}) == AG4_UNSUPPORTED);
    CHECK(status_run(c, {item_set("whatever", "x", field_id(1))}) == AG4_UNSUPPORTED);
    CHECK(run(c, {item_remove(field_id(1))}).body == want("v", {"TITLE=a"}));
}

TEST_CASE("vorbis per tag: P4, an entry a field change dropped takes no append or replace; a Remove changes nothing", "[vorbis-write]") {
    const Comment c("v", {"TITLE=a", "ARTIST=b"});
    CHECK(status_run(c, {field_remove(Field::Title), item_text(ItemOp::ReplaceText, field_id(0), "x")}) == AG4_UNSUPPORTED);
    CHECK(status_run(c, {field_remove(Field::Title), item_text(ItemOp::AppendText, field_id(0), "x")}) == AG4_UNSUPPORTED);
    CHECK(run(c, {field_remove(Field::Title), item_remove(field_id(0))}).body == want("v", {"ARTIST=b"}));
    // the further fields of a name set that a batch drops
    const Comment aliases("v", {"YEAR=1999", "TITLE=T", "DATE=2001"});
    CHECK(status_run(aliases, {field_set(Field::Year, "2020"), item_text(ItemOp::ReplaceText, field_id(2), "x")}) == AG4_UNSUPPORTED);
    // the field a batch rewrites keeps the ID of the entry it replaced
    CHECK(run(c, {field_set(Field::Title, "x"), item_text(ItemOp::ReplaceText, field_id(0), "y")}).body == want("v", {"TITLE=y", "ARTIST=b"}));
    CHECK(run(aliases, {field_set(Field::Year, "2020"), item_text(ItemOp::ReplaceText, field_id(0), "y")}).body ==
          want("v", {"DATE=y", "TITLE=T"}));
    // a text call after the drop that creates an entry of the same ID makes it live again
    CHECK(run(c, {field_remove(Field::Title), item_set("TITLE", "n", field_id(0)), item_text(ItemOp::ReplaceText, field_id(0), "m")}).body ==
          want("v", {"ARTIST=b", "TITLE=m"}));
}

TEST_CASE("vorbis per tag: the vendor string can be replaced, not removed and not appended to", "[vorbis-write]") {
    const Comment c("v", {"TITLE=a"});
    CHECK(status_run(c, {item_remove(kVendorId)}) == AG4_UNSUPPORTED);
    CHECK(status_run(c, {item_text(ItemOp::AppendText, kVendorId, "x")}) == AG4_UNSUPPORTED);
    CHECK(status_run(c, {item_set("whatever", "x", kVendorId)}) == AG4_UNSUPPORTED);
    const VorbisCommentBuilt b = run(c, {item_text(ItemOp::ReplaceText, kVendorId, "")});
    CHECK(b.body == want("", {"TITLE=a"}));
    // the empty vendor reads back as a vendor of length 0
    const Comment back(b.body);
    REQUIRE(back.tag.items.size() == 2);
    CHECK(back.tag.items[0].raw.length == 4);
}

TEST_CASE("vorbis per tag: unchanged, the comment as it was read: a SetText with the value the field has", "[vorbis-write]") {
    const Comment c("v", {"TITLE=a", "title=b"});
    const VorbisCommentBuilt b = run(c, {item_set("TITLE", "a")});
    CHECK(b.unchanged);
    CHECK(b.infos.empty());
    CHECK(b.warnings.empty());   // the P2 warning is not kept for a save that changes nothing
    CHECK(b.body == c.body);
    CHECK_FALSE(run(c, {item_set("TITLE", "c")}).unchanged);
    CHECK_FALSE(run(c, {item_set("NEW", "c")}).unchanged);
    CHECK_FALSE(run(c, {item_remove(field_id(1))}).unchanged);
    CHECK_FALSE(run(c, {item_text(ItemOp::ReplaceText, kVendorId, "w")}).unchanged);
    CHECK(run(c, {item_text(ItemOp::ReplaceText, kVendorId, "v")}).unchanged);
    CHECK(run(c, {item_text(ItemOp::ReplaceText, field_id(0), "a")}).unchanged);
    CHECK(run(c, {}).unchanged);
    // a change and its undoing
    CHECK(run(c, {item_set("TITLE", "c"), item_set("TITLE", "a")}).unchanged);
    // a field batch that rewrites what is there under the canonical name
    const Comment canonical("v", {"TITLE=a"});
    CHECK(run(canonical, {field_set(Field::Title, "a")}).unchanged);
    CHECK_FALSE(run(canonical, {field_set(Field::Title, "b")}).unchanged);
    // a raw field that is not valid UTF-8 stays as it is while it is unchanged
    Bytes payload = want("v", {"TITLE=a"});
    payload.back() = std::byte{0xE9};   // TITLE=<Latin-1 e acute>
    const Comment latin(payload);
    CHECK(run(latin, {}).unchanged);
    CHECK(run(latin, {}).body == payload);
}

TEST_CASE("vorbis per tag: P9, more fields than MaxItemsPerTag, a body above MaxTagSize or above 24 bits", "[vorbis-write]") {
    const Comment c("v", {"A=1", "B=2", "C=3"});
    Limits two;
    two.max_items_per_tag = 2;
    CHECK(status_run(c, {}, two) == AG4_LIMIT_EXCEEDED);
    CHECK(status_run(c, {item_remove(field_id(0))}, two) == AG4_OK);   // two fields are within the limit
    CHECK(status_run(c, {item_set("D", "4")}, two) == AG4_LIMIT_EXCEEDED);
    Limits three;
    three.max_items_per_tag = 3;
    CHECK(status_run(c, {}, three) == AG4_OK);
    Limits small;
    small.max_tag_size = want("v", {"A=1", "B=2", "C=3"}).size() - 1;
    CHECK(status_run(c, {}, small) == AG4_LIMIT_EXCEEDED);
    small.max_tag_size += 1;
    CHECK(status_run(c, {}, small) == AG4_OK);
    CHECK(status_run(c, {item_set("A", std::string(0x1000000, 'x'))}) == AG4_LIMIT_EXCEEDED);
    // the body of exactly 0xFFFFFF bytes fits, one more does not
    const std::string rest_of = std::string(0xFFFFFF - want("v", {"A="}).size(), 'x');
    const Comment one("v", {"A=1"});
    Limits wide;
    wide.max_tag_size = 1ull << 30;
    CHECK(status_run(one, {item_set("A", rest_of)}, wide) == AG4_OK);
    CHECK(status_run(one, {item_set("A", rest_of + "x")}, wide) == AG4_LIMIT_EXCEEDED);
}

TEST_CASE("vorbis per tag: refusals of the text calls and the field calls", "[vorbis-write]") {
    const Comment c("v", {"TITLE=a"});
    CHECK(status_run(c, {field_set(Field::Rating, "any text")}) == AG4_OK);
    CHECK(status_run(c, {field_set(Field::TrackTotal, "1/2")}) == AG4_INVALID_ARGUMENT);
    CHECK(status_run(c, {field_set(Field::Track, "1/2/3")}) == AG4_INVALID_ARGUMENT);
    CHECK(status_run(c, {field_set(Field::None, "x")}) == AG4_INVALID_ARGUMENT);
    CHECK(status_run(c, {item_set("", "x")}) == AG4_INVALID_ARGUMENT);
    CHECK(status_run(c, {item_set("A=B", "x")}) == AG4_INVALID_ARGUMENT);
    CHECK(status_run(c, {item_set("A\x7E", "x")}) == AG4_INVALID_ARGUMENT);
    CHECK(status_run(c, {item_set("\x1F", "x")}) == AG4_INVALID_ARGUMENT);
    CHECK(run(c, {item_set(" ", "x")}).body == want("v", {"TITLE=a", " =x"}));
}

TEST_CASE("vorbis per tag: a damaged comment is refused", "[vorbis-write]") {
    Bytes payload = want("v", {"TITLE=a"});
    payload.pop_back();   // the last field runs past the end by two bytes (pop_back, not resize: gcc 15 -Wstringop-overflow takes a shrinking resize for a huge grow)
    payload.pop_back();
    const Comment c(payload);
    REQUIRE(c.tag.damaged);
    CHECK(status_run(c, {item_set("X", "y")}) == AG4_UNSUPPORTED);
}

TEST_CASE("vorbis_valid_key: one or more bytes from 0x20 to 0x7D, not an equals sign", "[vorbis-write]") {
    CHECK_FALSE(vorbis_valid_key(""));
    CHECK_FALSE(vorbis_valid_key("A=B"));
    CHECK_FALSE(vorbis_valid_key("A\x7E"));
    CHECK_FALSE(vorbis_valid_key("\x1F"));
    CHECK_FALSE(vorbis_valid_key("\xC3\xA9"));
    CHECK(vorbis_valid_key(" "));
    CHECK(vorbis_valid_key("MyKey"));
    CHECK(vorbis_valid_key("A}"));
}

// ---- Task 4 fix round 1: raw names and values of the stored fields, and several IDs for one entry.

TEST_CASE("vorbis per tag: a Latin-1 value is replaced by the UTF-8 bytes of the request, whatever the reader decoded", "[vorbis-write]") {
    Bytes payload = want("v", {"TITLE=a"});
    payload.back() = std::byte{0xE9};   // TITLE=<Latin-1 e acute>, read as the text e acute through the fallback
    const Comment c(payload);
    REQUIRE(c.tag.items[1].texts.front() == "\xC3\xA9");
    const VorbisCommentBuilt set = run(c, {item_set("TITLE", "\xC3\xA9")});
    CHECK(set.body == want("v", {"TITLE=\xC3\xA9"}));
    CHECK_FALSE(set.unchanged);
    const VorbisCommentBuilt replace = run(c, {item_text(ItemOp::ReplaceText, field_id(0), "\xC3\xA9")});
    CHECK(replace.body == want("v", {"TITLE=\xC3\xA9"}));
    CHECK_FALSE(replace.unchanged);
    // an appended field is a new field: the Latin-1 one stays as it is, the new one is UTF-8
    const VorbisCommentBuilt app = run(c, {item_text(ItemOp::AppendText, field_id(0), "\xC3\xA9")});
    Bytes want_app = want("v", {"TITLE=a", "TITLE=\xC3\xA9"});
    want_app[4 + 1 + 4 + 4 + 6] = std::byte{0xE9};   // vendor length, "v", count, field length, "TITLE=": the byte of the first field's value
    CHECK(app.body == want_app);
}

TEST_CASE("vorbis per tag: a stored field name that is not UTF-8 stays as stored under SetText, ReplaceText and AppendText", "[vorbis-write]") {
    const Comment c(want("v", {"Ti\xE9=a"}));   // the name is Latin-1 (reported by the reader, kept as it is)
    const VorbisCommentBuilt set = run(c, {item_set("X", "b", field_id(0))});
    CHECK(set.body == want("v", {"Ti\xE9=b"}));
    const VorbisCommentBuilt replace = run(c, {item_text(ItemOp::ReplaceText, field_id(0), "b")});
    CHECK(replace.body == want("v", {"Ti\xE9=b"}));
    const VorbisCommentBuilt app = run(c, {item_text(ItemOp::AppendText, field_id(0), "c")});
    CHECK(app.body == want("v", {"Ti\xE9=a", "Ti\xE9=c"}));
    // the same value: nothing changes
    CHECK(run(c, {item_text(ItemOp::ReplaceText, field_id(0), "a")}).unchanged);
}

TEST_CASE("vorbis per tag: a by-key SetText on an entry with another ID makes the ID of the call reach it too", "[vorbis-write]") {
    const Comment c("v", {"YEAR=1999", "TITLE=T"});
    // the field change rewrites YEAR as DATE (ID of the YEAR item); the SetText finds DATE by its key and records its target
    CHECK(run(c, {field_set(Field::Year, "2020"), item_set("DATE", "x", 100), item_text(ItemOp::ReplaceText, 100, "y")}).body ==
          want("v", {"DATE=y", "TITLE=T"}));
    // the ID of the model still reaches it
    CHECK(run(c, {field_set(Field::Year, "2020"), item_set("DATE", "x", 100), item_text(ItemOp::ReplaceText, field_id(0), "y")}).body ==
          want("v", {"DATE=y", "TITLE=T"}));
    // two provisional IDs on one entry: both reach it
    const std::vector<TagChange> two = {field_set(Field::Year, "2020"), item_set("DATE", "x", 100), item_set("DATE", "z", 101)};
    std::vector<TagChange> a = two, b = two, d = two;
    a.emplace_back(item_text(ItemOp::ReplaceText, 100, "a"));
    b.emplace_back(item_text(ItemOp::ReplaceText, 101, "b"));
    d.emplace_back(item_remove(100));
    CHECK(run(c, a).body == want("v", {"DATE=a", "TITLE=T"}));
    CHECK(run(c, b).body == want("v", {"DATE=b", "TITLE=T"}));
    CHECK(run(c, d).body == want("v", {"TITLE=T"}));
    // an entry a field change made without an ID
    const Comment none("v", {"TITLE=T"});
    CHECK(run(none, {field_set(Field::Artist, "A"), item_set("ARTIST", "x", 100), item_set("ARTIST", "z", 101), item_text(ItemOp::ReplaceText, 100, "r")}).body ==
          want("v", {"TITLE=T", "ARTIST=r"}));
    CHECK(run(none, {field_set(Field::Artist, "A"), item_set("ARTIST", "x", 100), item_set("ARTIST", "z", 101), item_text(ItemOp::ReplaceText, 101, "r")}).body ==
          want("v", {"TITLE=T", "ARTIST=r"}));
}

// ---- The fix wave of the final review.  D1 (owner, 2026-11-09): per tag, Year and Date are one slot and the later call wins; the field path keeps "Date wins".

TEST_CASE("vorbis per tag: Year and Date are one slot in a batch: the later call wins, for a set and a removal, in both orders (D1)", "[vorbis-write]") {
    const Comment c("v", {"DATE=2000", "ALBUM=k"});
    CHECK(run(c, {field_set(Field::Date, "2001"), field_set(Field::Year, "1999")}).body == want("v", {"DATE=1999", "ALBUM=k"}));
    CHECK(run(c, {field_set(Field::Year, "1999"), field_set(Field::Date, "2001")}).body == want("v", {"DATE=2001", "ALBUM=k"}));
    CHECK(run(c, {field_remove(Field::Date), field_set(Field::Year, "1999")}).body == want("v", {"DATE=1999", "ALBUM=k"}));
    CHECK(run(c, {field_remove(Field::Year), field_set(Field::Date, "2001")}).body == want("v", {"DATE=2001", "ALBUM=k"}));
    CHECK(run(c, {field_set(Field::Year, "1999"), field_remove(Field::Date)}).body == want("v", {"ALBUM=k"}));
    CHECK(run(c, {field_set(Field::Date, "2001"), field_remove(Field::Year)}).body == want("v", {"ALBUM=k"}));
    // YEAR stored: the one set is written under DATE where YEAR stood
    const Comment year("v", {"YEAR=2000", "ALBUM=k"});
    CHECK(run(year, {field_remove(Field::Date), field_set(Field::Year, "1999")}).body == want("v", {"DATE=1999", "ALBUM=k"}));
}

TEST_CASE("vorbis field path: Date wins over Year whatever the order of the edits (D1 leaves it)", "[vorbis-write]") {
    const Comment c("v", {"DATE=2000", "ALBUM=k"});
    const auto built = [&](const EditSet& e) { return build_vorbis_comment(&c.tag, c.src, e).body; };
    EditSet date_year, year_date, removed_date_year, year_removed_date, date_removed_year;
    date_year.set(Field::Date, "2001");
    date_year.set(Field::Year, "1999");
    CHECK(built(date_year) == want("v", {"DATE=2001", "ALBUM=k"}));
    year_date.set(Field::Year, "1999");
    year_date.set(Field::Date, "2001");
    CHECK(built(year_date) == want("v", {"DATE=2001", "ALBUM=k"}));
    removed_date_year.remove(Field::Date);
    removed_date_year.set(Field::Year, "1999");
    CHECK(built(removed_date_year) == want("v", {"ALBUM=k"}));
    year_removed_date.set(Field::Year, "1999");
    year_removed_date.remove(Field::Date);
    CHECK(built(year_removed_date) == want("v", {"ALBUM=k"}));
    date_removed_year.set(Field::Date, "2001");
    date_removed_year.remove(Field::Year);
    CHECK(built(date_removed_year) == want("v", {"DATE=2001", "ALBUM=k"}));
}

TEST_CASE("vorbis per tag: a field change neither finds nor drops an Opaque field of its names: it can only be removed by its ID", "[vorbis-write]") {
    const Comment alone("v", {"TITLE", "ARTIST=a"});
    REQUIRE(alone.tag.items[1].kind == ItemKind::Opaque);
    CHECK(run(alone, {field_set(Field::Title, "x")}).body == want("v", {"TITLE", "ARTIST=a", "TITLE=x"}));
    CHECK(run(alone, {field_remove(Field::Title)}).unchanged);
    CHECK(run(alone, {field_remove(Field::Title)}).body == want("v", {"TITLE", "ARTIST=a"}));
    const Comment with_text("v", {"TITLE", "TITLE=b", "ARTIST=a"});
    CHECK(run(with_text, {field_set(Field::Title, "x")}).body == want("v", {"TITLE", "TITLE=x", "ARTIST=a"}));
    CHECK(run(with_text, {field_remove(Field::Title)}).body == want("v", {"TITLE", "ARTIST=a"}));
    const Comment number("v", {"TRACKNUMBER", "ALBUM=k"});
    CHECK(run(number, {field_set(Field::Track, "3")}).body == want("v", {"TRACKNUMBER", "ALBUM=k", "TRACKNUMBER=3"}));
    CHECK(run(alone, {item_remove(field_id(0))}).body == want("v", {"ARTIST=a"}));
}

TEST_CASE("vorbis field path: an Opaque field of the names of an edit is rewritten or dropped as before", "[vorbis-write]") {
    const Comment alone("v", {"TITLE", "ARTIST=a"});
    const Comment with_text("v", {"TITLE", "TITLE=b", "ARTIST=a"});
    EditSet title, removal;
    title.set(Field::Title, "x");
    removal.remove(Field::Title);
    CHECK(build_vorbis_comment(&alone.tag, alone.src, title).body == want("v", {"TITLE=x", "ARTIST=a"}));
    CHECK(build_vorbis_comment(&with_text.tag, with_text.src, title).body == want("v", {"TITLE=x", "ARTIST=a"}));
    CHECK(build_vorbis_comment(&alone.tag, alone.src, removal).body == want("v", {"ARTIST=a"}));
    CHECK(build_vorbis_comment(&with_text.tag, with_text.src, removal).body == want("v", {"ARTIST=a"}));
}

// ---- pictures (step 5, P4, P18): a Vorbis comment takes no AddPicture; the call layer excludes it, the codec refuses it as an internal error

TEST_CASE("vorbis per tag: an AddPicture is an internal error, a withdrawn one is skipped", "[vorbis-write][picture]") {
    const MemorySource src(std::span<const std::byte>{});
    ItemChange add;
    add.op = ItemOp::AddPicture;
    add.target = 100;
    add.key = "METADATA_BLOCK_PICTURE";
    add.bytes = {std::byte{1}};
    add.picture.mime = "image/png";
    add.picture.format = ImageFormat::Png;
    try {
        (void)build_vorbis_comment_changes(nullptr, src, {add}, Limits::defaults());
        FAIL("an AddPicture is refused");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_INTERNAL);
        CHECK(std::string(f.what()) == "a picture cannot be written into this tag");
    }
    add.withdrawn = true;
    const VorbisCommentBuilt skipped = build_vorbis_comment_changes(nullptr, src, {add}, Limits::defaults());
    const VorbisCommentBuilt none = build_vorbis_comment_changes(nullptr, src, {}, Limits::defaults());
    CHECK(skipped.body == none.body);
    // an existing comment: the same
    const Comment c("v", {"A=1"});
    try {
        add.withdrawn = false;
        (void)run(c, {add});
        FAIL("an AddPicture is refused");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_INTERNAL);
        CHECK(std::string(f.what()) == "a picture cannot be written into this tag");
    }
    add.withdrawn = true;
    CHECK(run(c, {add}).unchanged);
}
