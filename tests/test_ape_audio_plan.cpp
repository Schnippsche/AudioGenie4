// SPDX-License-Identifier: LGPL-2.1-or-later
// The general fields in Monkey's Audio and WavPack files (step 7a): resolve_ape_audio and the plan of the whole file, as a pure function.  The rules are B3 to
// B8 and Q1 to Q5 of docs/formats/tag-level-writing.md.
#include "catch2/catch_amalgamated.hpp"

#include "config/values.hpp"
#include "session/analyze.hpp"
#include "session/tag_edits.hpp"
#include "support/ape_builder.hpp"
#include "support/wavpack_builder.hpp"
#include "support/write_checks.hpp"
#include "tags/fields.hpp"
#include "write/ape_audio_plan.hpp"
#include "write/plan_regions.hpp"
#include "write/resolve_fields.hpp"

#include <algorithm>
#include <string>
#include <vector>

using namespace ag4;
using writecheck::Bytes;

namespace {

enum class Kind { Ape, WavPack };
struct Kinds {
    static auto both() { return GENERATE(Kind::Ape, Kind::WavPack); }
};

Bytes audio(Kind kind) {
    return kind == Kind::Ape ? testsupport::apeb::build(testsupport::apeb::Spec{}).bytes : testsupport::wvb::build(testsupport::wvb::Params{}).bytes;
}

Bytes cat(std::initializer_list<Bytes> parts) { return writecheck::mb::cat(parts); }

Bytes text(const std::string& s) {
    Bytes b;
    for (const char c : s) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    return b;
}

// A Lyrics3 v2 tag with the extended title.
Bytes lyrics3(const std::string& title) {
    std::string body = "LYRICSBEGININD0000200ETT";
    const std::string size = std::to_string(title.size()), whole_digits = "000000";
    body += std::string(5 - size.size(), '0') + size + title;
    const std::string length = std::to_string(body.size());
    return text(body + whole_digits.substr(length.size()) + length + "LYRICS200");
}

struct Song {
    Kind kind;
    Bytes bytes;
    FileModel model;
    Song(Kind k, Bytes b) : kind(k), bytes(std::move(b)) {
        const MemorySource src{std::span<const std::byte>(bytes)};
        model = read_model(src, k == Kind::Ape ? "ape" : "wv", ConfigValues(), false);
    }
    uint64_t id(bool (*is)(TagType)) const {
        for (const TagInstance& t : model.tags)
            if (is(t.type)) return t.id;
        FAIL("no such tag");
        return 0;
    }
    WritePlan plan(const TagEdits& e, const ConfigValues& c = ConfigValues()) const {
        const MemorySource src{std::span<const std::byte>(bytes)};
        return plan_ape_audio_tags(model, src, e, c);
    }
    Bytes saved(const TagEdits& e, const ConfigValues& c = ConfigValues()) const { return writecheck::apply_plan(plan(e, c), bytes); }
    std::string first(Field f) const {
        const std::vector<std::string> v = field_values(model, f);
        return v.empty() ? "<none>" : v.front();
    }
};

TagEdits fields(const std::vector<FieldEdit>& edits) {
    EditSet s;
    for (const FieldEdit& e : edits) {
        if (e.value) s.set(e.field, *e.value);
        else s.remove(e.field);
    }
    TagEdits t;
    t.add_fields(s);
    return t;
}

FieldEdit set(Field f, const std::string& v) { return FieldEdit{f, v}; }
FieldEdit gone(Field f) { return FieldEdit{f, std::nullopt}; }

ConfigValues policy(int64_t p) {
    ConfigValues c;
    c.assign_int(AG4_OPT_SECONDARY_TAGS, p);
    return c;
}

int count(const std::vector<std::string>& v, const std::string& what) {
    return static_cast<int>(std::count_if(v.begin(), v.end(), [&](const std::string& s) { return s == what; }));
}

bool is_v2(TagType t) { return is_id3v2(t); }
bool is_apetag(TagType t) { return is_ape(t); }

ag4_status refused(const Song& s, const TagEdits& e, std::string* message = nullptr) {
    return writecheck::status_of([&] { (void)s.plan(e); }, message);
}

const Bytes kV2 = writecheck::id3v2_tag(300, "V2 title", "V2 artist");
const Bytes kApe = writecheck::ape_tag("Title", "Ape title");
const Bytes kV1 = writecheck::id3v1_tag("V1 title", "V1 artist");

}  // namespace

TEST_CASE("ape audio fields: the APE tag at the end is the primary, a file without one gets a new one in front of the ID3v1 tag", "[ape-audio][set-field]") {
    const Kind k = Kinds::both();
    const Song with(k, cat({audio(k), kApe}));
    CHECK(with.saved(fields({set(Field::Title, "New")})) == cat({audio(k), writecheck::ape_tag("Title", "New")}));

    const Song v1(k, cat({audio(k), kV1}));   // Review Focus 1
    const Song after(k, v1.saved(fields({set(Field::Title, "New")})));
    REQUIRE(after.model.tags.size() == 2);
    CHECK(is_ape(after.model.tags[0].type));
    CHECK(after.model.tags[1].type == TagType::Id3v1);
    CHECK(after.first(Field::Title) == "New");
    CHECK(after.first(Field::Artist) == "V1 artist");
    CHECK(Bytes(after.bytes.end() - 128, after.bytes.end()) == writecheck::id3v1_tag("New", "V1 artist"));   // the sync
}

TEST_CASE("ape audio fields: the caller's new APE tag is the primary, also in place of one the set removes", "[ape-audio][set-field]") {
    const Kind k = Kinds::both();
    const Song s(k, cat({audio(k), kApe}));
    TagEdits e = fields({set(Field::Artist, "A")});
    e.remove_tag(s.id(is_apetag));
    const uint64_t fresh = uint64_t{1} << 40;
    e.add_new(fresh, TagType::Ape2);
    e.append(fresh, FieldEdit{Field::Title, std::string("T")});
    const Song after(k, s.saved(e));
    REQUIRE(after.model.tags.size() == 1);
    CHECK(after.model.tags[0].items.size() == 2);
    CHECK(after.first(Field::Title) == "T");
    CHECK(after.first(Field::Artist) == "A");
}

TEST_CASE("ape audio fields: an APE tag at the start that stays refuses the set (Q1, B7), its removal lifts it", "[ape-audio][set-field]") {
    const Kind k = Kinds::both();
    const Bytes back = GENERATE(Bytes(), kApe);
    // an APE tag at the start is found by its header
    Bytes front = kApe;
    Bytes header(kApe.end() - 32, kApe.end());
    header[23] = std::byte{0xA0};
    front.insert(front.begin(), header.begin(), header.end());
    front[front.size() - 32 + 23] = std::byte{0x80};
    const Song s(k, cat({front, audio(k), back}));
    REQUIRE(s.model.tags.front().position == TagPosition::Start);
    std::string message;
    CHECK(refused(s, fields({set(Field::Title, "New")}), &message) == AG4_UNSUPPORTED);
    CHECK(message == "the general fields are not written while an APE tag stands at the start of the file");
    TagEdits e = fields({set(Field::Title, "New")});
    e.remove_tag(s.model.tags.front().id);
    const Song after(k, s.saved(e));
    REQUIRE(after.model.tags.size() == 1);
    CHECK(after.model.tags[0].position == TagPosition::End);
    CHECK(after.first(Field::Title) == "New");
}

TEST_CASE("ape audio fields: a damaged APE tag refuses the set (Q2), its removal lifts it", "[ape-audio][set-field]") {
    const Kind k = Kinds::both();
    Bytes damaged = kApe;
    damaged[0] = std::byte{0xFF};   // the size of the first item leads out of the tag
    damaged[1] = std::byte{0xFF};
    const Song s(k, cat({audio(k), damaged}));
    REQUIRE(s.model.tags.size() == 1);
    REQUIRE(s.model.tags[0].damaged);
    CHECK(refused(s, fields({set(Field::Title, "New")})) == AG4_UNSUPPORTED);
    CHECK(refused(s, fields({gone(Field::Title)})) == AG4_UNSUPPORTED);
    TagEdits e = fields({set(Field::Title, "New")});
    e.remove_tag(s.model.tags[0].id);
    CHECK(Song(k, s.saved(e)).first(Field::Title) == "New");
}

TEST_CASE("ape audio fields: removals alone make no APE tag (Q3), the ID3v1 tag follows the policy", "[ape-audio][set-field]") {
    const Kind k = Kinds::both();
    const char* const kInfo = "the file has no APE tag: there is nothing to remove";
    const TagEdits e = fields({gone(Field::Title)});
    const Song none(k, audio(k));
    CHECK(none.saved(e) == none.bytes);
    CHECK(count(none.plan(e).infos, kInfo) == 1);
    const Song v1(k, cat({audio(k), kV1}));
    CHECK(count(v1.plan(e).infos, kInfo) == 1);
    CHECK(v1.saved(e) == cat({audio(k), writecheck::id3v1_tag("", "V1 artist")}));
    CHECK(v1.saved(e, policy(AG4_SECONDARY_REMOVE)) == audio(k));
    CHECK(v1.saved(e, policy(AG4_SECONDARY_LEAVE)) == v1.bytes);
}

TEST_CASE("ape audio fields: the ID3v1 tag follows SecondaryTags", "[ape-audio][set-field]") {
    const Kind k = Kinds::both();
    const Song s(k, cat({audio(k), kApe, kV1}));
    const std::string longer(40, 'x');
    const TagEdits e = fields({set(Field::Title, longer)});
    const Bytes ape = writecheck::ape_tag("Title", longer);
    CHECK(s.saved(e) == cat({audio(k), ape, writecheck::id3v1_tag(longer.substr(0, 30), "V1 artist")}));
    CHECK(s.plan(e).warnings.size() == 1);   // the cut
    CHECK(s.saved(e, policy(AG4_SECONDARY_REMOVE)) == cat({audio(k), ape}));
    CHECK(s.saved(e, policy(AG4_SECONDARY_LEAVE)) == cat({audio(k), ape, kV1}));
    TagEdits both = fields({set(Field::Title, "T")});
    both.append(s.model.tags.back().id, FieldEdit{Field::Artist, std::string("per tag")});
    const WritePlan kept = s.plan(both, policy(AG4_SECONDARY_REMOVE));
    CHECK(count(kept.infos, "the ID3v1 tag was not removed: the set changes it per tag") == 1);
}

TEST_CASE("ape audio fields: an ID3v2 tag in front is left, with an info (B3), and a removed field it still holds with a warning (B4)", "[ape-audio][set-field]") {
    const Kind k = Kinds::both();
    const char* const kInfo = "the ID3v2 tag was not changed";
    const char* const kStill = "the ID3v2 tag still holds Title, so the field still reads its value";
    const Song s(k, cat({kV2, audio(k), kApe}));
    const WritePlan p = s.plan(fields({set(Field::Title, "New")}));
    CHECK(count(p.infos, kInfo) == 1);
    CHECK(p.warnings.empty());
    CHECK(writecheck::apply_plan(p, s.bytes) == cat({kV2, audio(k), writecheck::ape_tag("Title", "New")}));

    CHECK(count(s.plan(fields({gone(Field::Title)})).warnings, kStill) == 1);
    CHECK(count(s.plan(fields({gone(Field::Album)})).warnings, kStill) == 0);
    TagEdits with = fields({gone(Field::Title)});
    with.remove_tag(s.id(is_v2));
    CHECK(s.plan(with).warnings.empty());
    CHECK(s.saved(with) == audio(k));
    TagEdits own = fields({gone(Field::Title)});   // the caller removes the field there too: nothing is left to warn about
    own.append(s.id(is_v2), FieldEdit{Field::Title, std::nullopt});
    const WritePlan both = s.plan(own);
    CHECK(both.warnings.empty());
    CHECK(count(both.infos, kInfo) == 0);
    CHECK(Song(k, writecheck::apply_plan(both, s.bytes)).first(Field::Title) == "<none>");
    const Song none(k, cat({kV2, audio(k)}));   // also where no APE tag is there to change
    CHECK(count(none.plan(fields({gone(Field::Title)})).warnings, kStill) == 1);
}

TEST_CASE("ape audio fields: a removed field that a Lyrics3 tag or an ID3v1 tag left alone still holds (B4)", "[ape-audio][set-field]") {
    const Kind k = Kinds::both();
    const Song s(k, cat({audio(k), kApe, lyrics3("L3 title"), kV1}));
    REQUIRE(s.model.tags.size() == 3);
    const WritePlan p = s.plan(fields({gone(Field::Title)}));
    CHECK(count(p.warnings, "the Lyrics3 tag still holds Title, so the field still reads its value") == 1);
    CHECK(count(p.infos, "the Lyrics3 tag was not changed") == 1);
    const Song v1(k, cat({audio(k), kApe, kV1}));
    const char* const kStill = "the ID3v1 tag still holds Title, so the field still reads its value";
    CHECK(count(v1.plan(fields({gone(Field::Title)}), policy(AG4_SECONDARY_LEAVE)).warnings, kStill) == 1);
    CHECK(count(v1.plan(fields({gone(Field::Title)})).warnings, kStill) == 0);
    CHECK(count(v1.plan(fields({gone(Field::Title)}), policy(AG4_SECONDARY_REMOVE)).warnings, kStill) == 0);
}

TEST_CASE("ape audio fields: the warning of B4 says what the saved file reads, also for a tag the set changes per tag", "[ape-audio][set-field]") {
    const Kind k = Kinds::both();
    const char* const kStill = "the ID3v2 tag still holds Title, so the field still reads its value";
    const Song s(k, cat({kV2, audio(k), kApe}));
    TagEdits other = fields({gone(Field::Title)});   // another field of the ID3v2 tag: its Title comes to light
    other.append(s.id(is_v2), FieldEdit{Field::Artist, "New"});
    CHECK(Song(k, s.saved(other)).first(Field::Title) != "<none>");
    CHECK(count(s.plan(other).warnings, kStill) == 1);

    TagEdits later = fields({gone(Field::Title)});   // the caller gives the APE tag a new Title behind the removal
    later.append(s.id([](TagType t) { return t == TagType::Ape2; }), FieldEdit{Field::Title, "Later"});
    CHECK(Song(k, s.saved(later)).first(Field::Title) == "Later");
    CHECK(s.plan(later).warnings.empty());

    const Song v1(k, cat({audio(k), kApe, kV1}));   // an ID3v1 tag changed per tag stays under every policy
    TagEdits own = fields({gone(Field::Title)});
    own.append(v1.id([](TagType t) { return t == TagType::Id3v1; }), FieldEdit{Field::Artist, "New"});
    CHECK(count(v1.plan(own, policy(AG4_SECONDARY_LEAVE)).warnings, "the ID3v1 tag still holds Title, so the field still reads its value") == 1);
    CHECK(count(v1.plan(own, policy(AG4_SECONDARY_REMOVE)).warnings, "the ID3v1 tag still holds Title, so the field still reads its value") == 1);
}

TEST_CASE("ape audio fields: the save tells of an ID3v1 tag that SecondaryTags removes, and of the ID3v2 tag also when it writes nothing", "[ape-audio][set-field]") {
    const Kind k = Kinds::both();
    const char* const kGone = "the ID3v1 tag was removed (SecondaryTags Remove)";
    const Song v1(k, cat({audio(k), kV1}));
    CHECK(count(v1.plan(fields({gone(Field::Title)}), policy(AG4_SECONDARY_REMOVE)).infos, kGone) == 1);
    CHECK(count(v1.plan(fields({set(Field::Title, "T")}), policy(AG4_SECONDARY_REMOVE)).infos, kGone) == 1);
    CHECK(count(v1.plan(fields({gone(Field::Title)})).infos, kGone) == 0);
    CHECK(count(v1.plan(fields({gone(Field::Title)}), policy(AG4_SECONDARY_LEAVE)).infos, kGone) == 0);

    const Song v2(k, cat({kV2, audio(k)}));   // no APE tag and a removal alone: the file is copied
    const WritePlan p = v2.plan(fields({gone(Field::Title)}));
    CHECK(count(p.infos, "the ID3v2 tag was not changed") == 1);
    CHECK(writecheck::apply_plan(p, v2.bytes) == v2.bytes);
}

TEST_CASE("monkey's audio: a whole APE tag inside the header data is never taken for a tag by a save", "[ape-audio][set-field]") {
    testsupport::apeb::Spec spec;
    spec.frames = 0;   // the header data end the file
    uint64_t size = 0;
    spec.header_data = testsupport::apeb::detail::ape_tag_bytes(testsupport::apeb::Spec{}, size);
    const Bytes a = testsupport::apeb::build(spec).bytes;
    const Song s(Kind::Ape, a);
    REQUIRE(s.model.tags.empty());
    const Bytes saved = s.saved(fields({set(Field::Title, "T")}));
    REQUIRE(saved.size() > a.size());
    CHECK(Bytes(saved.begin(), saved.begin() + static_cast<std::ptrdiff_t>(a.size())) == a);
    const Song again(Kind::Ape, saved);
    CHECK(again.first(Field::Title) == "T");
    TagEdits e;
    e.remove_tag(again.id([](TagType t) { return t == TagType::Ape2; }));
    CHECK(again.saved(e) == a);
}

TEST_CASE("wavpack: the bytes TAG inside the header of the first block are never taken for a tag by a save", "[ape-audio][set-field]") {
    Bytes a = audio(Kind::WavPack);
    a.resize(140);   // a short file: 128 bytes in front of its end lies the sample count of the first block header
    const Bytes tag = text("TAG");
    std::copy(tag.begin(), tag.end(), a.begin() + 12);
    const Song s(Kind::WavPack, cat({a, kApe}));
    REQUIRE(s.model.tags.size() == 1);
    TagEdits e;
    e.remove_tag(s.id([](TagType t) { return t == TagType::Ape2; }));
    CHECK(s.saved(e) == a);
    CHECK(Song(Kind::WavPack, a).model.tags.empty());
    CHECK(Song(Kind::WavPack, Song(Kind::WavPack, a).saved(fields({set(Field::Title, "T")}))).first(Field::Title) == "T");
}

TEST_CASE("ape audio fields: a set without a field copies the file; plan_ape_audio_save is the set of fields alone", "[ape-audio][set-field]") {
    const Kind k = Kinds::both();
    const Song s(k, cat({kV2, audio(k), kApe, kV1}));
    const MemorySource src{std::span<const std::byte>(s.bytes)};
    CHECK(writecheck::apply_plan(plan_ape_audio_save(s.model, src, EditSet{}, ConfigValues()), s.bytes) == s.bytes);
    EditSet e;
    e.set(Field::Title, "T");
    CHECK(writecheck::apply_plan(plan_ape_audio_save(s.model, src, e, ConfigValues()), s.bytes) == s.saved(fields({set(Field::Title, "T")})));
}
