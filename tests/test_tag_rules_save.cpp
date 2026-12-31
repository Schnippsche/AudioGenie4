// SPDX-License-Identifier: LGPL-2.1-or-later
// Writing by the rules of the general fields (docs/formats/tag-rules.md, W1 to W7 and X1 to X4).  The expected file is the one the calls per tag give
// that the rules name: those are proven against the references of tools/check/ by the tests of each format.
#include "catch2/catch_amalgamated.hpp"

#include "support/aac_builder.hpp"
#include "support/ape_builder.hpp"
#include "support/asf_vectors.hpp"
#include "support/flac_write_checks.hpp"
#include "support/id3v2_builder.hpp"
#include "support/mp4_vectors.hpp"
#include "support/ogg_vectors.hpp"
#include "support/picture_checks.hpp"
#include "support/plain_files.hpp"
#include "support/riff_builder.hpp"
#include "support/tag_save.hpp"
#include "support/tta_vectors.hpp"
#include "support/wavpack_builder.hpp"
#include "support/write_checks.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <random>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace tagsave;
using namespace plainfiles;

namespace {

bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
bool good(ag4_status st) { return st == AG4_OK || st == AG4_OK_WITH_WARNINGS; }

struct Config {
    ag4_config* c = nullptr;
    explicit Config(const std::string& text) {
        REQUIRE(ag4_config_create(&c, nullptr) == AG4_OK);
        ag4_error* err = nullptr;
        const ag4_status st = ag4_config_load(c, text.c_str(), -1, &err);
        INFO(text << " " << (st == AG4_OK ? std::string() : message_of(err)));
        REQUIRE(st == AG4_OK);
    }
    Config(const Config&) = delete;
    Config& operator=(const Config&) = delete;
    ~Config() { ag4_config_free(c); }
};

void rules(const Handle& h, const std::string& text) {
    const Config cfg(text);
    REQUIRE(ag4_set_tag_rules(h.file, cfg.c, nullptr) == AG4_OK);
}

struct Saved {
    ag4_status status = AG4_OK;
    std::string message;
};
Saved try_save(const Handle& h) {
    ag4_save_report report{};
    report.struct_size = sizeof report;
    ag4_error* e = nullptr;
    Saved s;
    s.status = ag4_save_changes(h.file, nullptr, &report, &e);
    if (e) s.message = message_of(e);
    return s;
}

std::string field_in(const Handle& h, int64_t tag, int32_t f) {
    int32_t needed = 0;
    if (ag4_get_tag_field(h.file, tag, f, nullptr, 0, &needed, nullptr) != AG4_OK || needed <= 1) return {};
    std::string text(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_tag_field(h.file, tag, f, text.data(), needed, &needed, nullptr) == AG4_OK);
    text.resize(static_cast<size_t>(needed) - 1);
    return text;
}

std::string field(const Handle& h, int32_t f) {
    char buf[1024];
    int32_t needed = 0;
    return ag4_get_field(h.file, f, buf, sizeof buf, &needed, nullptr) == AG4_OK ? std::string(buf) : std::string("<none>");
}

void put(const Handle& h, int32_t f, const char* value) { REQUIRE((value ? ag4_set_field(h.file, f, value, nullptr) : ag4_remove_field(h.file, f, nullptr)) == AG4_OK); }
void put_in(const Handle& h, int64_t tag, int32_t f, const char* value) {
    REQUIRE(tag != 0);
    REQUIRE((value ? ag4_set_tag_field(h.file, tag, f, value, nullptr) : ag4_remove_tag_field(h.file, tag, f, nullptr)) == AG4_OK);
}
int64_t add(const Handle& h, int32_t type) {
    int64_t id = 0;
    REQUIRE(ag4_add_tag(h.file, type, &id, nullptr) == AG4_OK);
    return id;
}

using Calls = std::function<void(const Handle&)>;

// The file after a save.
Bytes saved(const Bytes& input, const std::string& name, const Calls& calls, std::string* said = nullptr) {
    const TagFile s(input, name);
    calls(s.h);
    const Saved r = try_save(s.h);
    INFO(r.message);
    REQUIRE(good(r.status));
    if (said) *said = messages(s.h);
    return s.contents();
}

// The general fields under the rules give the file of the calls per tag.
void same(const Bytes& input, const std::string& name, const Calls& by_rules, const Calls& per_tag, std::string* said = nullptr) {
    const Bytes a = saved(input, name, by_rules, said), b = saved(input, name, per_tag);
    const auto at = std::mismatch(a.begin(), a.end(), b.begin(), b.end()).first - a.begin();
    INFO(name << ": " << a.size() << " and " << b.size() << " bytes, the first difference at " << at);
    CHECK((a == b));
}

// A file with new tags, each with a title and what `more` puts in.
Bytes with_tags(const Bytes& plain, const std::string& name, std::initializer_list<int32_t> types, const std::function<void(const Handle&, int32_t, int64_t)>& more = {}) {
    return saved(plain, name, [&](const Handle& h) {
        for (const int32_t type : types) {
            const int64_t id = add(h, type);
            put_in(h, id, AG4_FIELD_TITLE, ("Old " + std::to_string(type)).c_str());
            if (more) more(h, type, id);
        }
    });
}

int64_t id3v1_of(const Handle& h) { return tag_of(h, {AG4_TAG_ID3V1}); }

}  // namespace

TEST_CASE("rules: raw AAC without a list writes the tags that are there, else a new ID3v2 tag", "[tag-rules][save]") {
    same(aac(), "a.aac", [](const Handle& h) { put(h, AG4_FIELD_TITLE, "New"); }, [](const Handle& h) { put_in(h, add(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "New"); });
    const Bytes ape = with_tags(aac(), "a.aac", {AG4_TAG_APE2});
    same(ape, "a.aac", [](const Handle& h) { put(h, AG4_FIELD_TITLE, "New"); }, [](const Handle& h) { put_in(h, ape_of(h), AG4_FIELD_TITLE, "New"); });
    const Bytes both = with_tags(aac(), "a.aac", {AG4_TAG_APE2, AG4_TAG_ID3V1});
    const Calls in_both = [](const Handle& h) {
        put_in(h, ape_of(h), AG4_FIELD_TITLE, "New");
        put_in(h, id3v1_of(h), AG4_FIELD_TITLE, "New");
    };
    same(both, "a.aac", [](const Handle& h) { put(h, AG4_FIELD_TITLE, "New"); }, in_both);
    // SecondaryTags has its say while the lists are empty
    same(both, "a.aac", [](const Handle& h) { rules(h, "SecondaryTags = Leave"); put(h, AG4_FIELD_TITLE, "New"); }, [](const Handle& h) { put_in(h, ape_of(h), AG4_FIELD_TITLE, "New"); });
    same(both, "a.aac", [](const Handle& h) { rules(h, "SecondaryTags = Remove"); put(h, AG4_FIELD_TITLE, "New"); }, [](const Handle& h) {
        put_in(h, ape_of(h), AG4_FIELD_TITLE, "New");
        REQUIRE(ag4_remove_tag(h.file, id3v1_of(h), nullptr) == AG4_OK);
    });
    same(both, "a.aac", [](const Handle& h) { rules(h, "SecondaryTags = Leave\nAac.Write = Ape, Id3v1"); put(h, AG4_FIELD_TITLE, "New"); }, in_both);
}

TEST_CASE("rules: TTA without a list writes the tags that are there, else a new APE tag", "[tag-rules][save][tta-write]") {
    const Calls title = [](const Handle& h) { put(h, AG4_FIELD_TITLE, "New"); };
    same(tta(), "a.tta", title, [](const Handle& h) { put_in(h, add(h, AG4_TAG_APE2), AG4_FIELD_TITLE, "New"); });
    const Bytes three = with_tags(tta(), "a.tta", {AG4_TAG_ID3V2_3, AG4_TAG_APE2, AG4_TAG_ID3V1});
    same(three, "a.tta", title, [](const Handle& h) {
        for (const int64_t id : {id3v2_of(h), ape_of(h), id3v1_of(h)}) put_in(h, id, AG4_FIELD_TITLE, "New");
    });
    const Bytes v2 = with_tags(tta(), "a.tta", {AG4_TAG_ID3V2_4});
    same(v2, "a.tta", title, [](const Handle& h) { put_in(h, id3v2_of(h), AG4_FIELD_TITLE, "New"); });
    // SecondaryTags has its say while the lists are empty
    const Bytes both = with_tags(tta(), "a.tta", {AG4_TAG_APE2, AG4_TAG_ID3V1});
    same(both, "a.tta", [](const Handle& h) { rules(h, "SecondaryTags = Leave"); put(h, AG4_FIELD_TITLE, "New"); }, [](const Handle& h) { put_in(h, ape_of(h), AG4_FIELD_TITLE, "New"); });
    same(both, "a.tta", [](const Handle& h) { rules(h, "SecondaryTags = Remove"); put(h, AG4_FIELD_TITLE, "New"); }, [](const Handle& h) {
        put_in(h, ape_of(h), AG4_FIELD_TITLE, "New");
        REQUIRE(ag4_remove_tag(h.file, id3v1_of(h), nullptr) == AG4_OK);
    });
    // lists of the application
    same(tta(), "a.tta", [](const Handle& h) { rules(h, "Tta.Write = Id3v2:create, Id3v1:create"); put(h, AG4_FIELD_TITLE, "New"); }, [](const Handle& h) {
        put_in(h, add(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "New");
        put_in(h, add(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "New");
    });
    const TagFile s(three, "a.tta");
    CHECK(field(s.h, AG4_FIELD_TITLE) == "Old " + std::to_string(AG4_TAG_APE2));
    rules(s.h, "Tta.Read = Id3v1");
    CHECK(field(s.h, AG4_FIELD_TITLE) == "Old " + std::to_string(AG4_TAG_ID3V1));
}

TEST_CASE("rules: Musepack without a list writes the tags that are there, else a new APE tag", "[tag-rules][save][musepack-write]") {
    const Bytes plain = GENERATE(0, 1) ? musepack7() : musepack();
    const Calls title = [](const Handle& h) { put(h, AG4_FIELD_TITLE, "New"); };
    same(plain, "a.mpc", title, [](const Handle& h) { put_in(h, add(h, AG4_TAG_APE2), AG4_FIELD_TITLE, "New"); });
    const Bytes three = with_tags(plain, "a.mpc", {AG4_TAG_ID3V2_3, AG4_TAG_APE2, AG4_TAG_ID3V1});
    same(three, "a.mpc", title, [](const Handle& h) {
        for (const int64_t id : {id3v2_of(h), ape_of(h), id3v1_of(h)}) put_in(h, id, AG4_FIELD_TITLE, "New");
    });
    const Bytes v2 = with_tags(plain, "a.mpc", {AG4_TAG_ID3V2_4});
    same(v2, "a.mpc", title, [](const Handle& h) { put_in(h, id3v2_of(h), AG4_FIELD_TITLE, "New"); });
    // SecondaryTags has its say while the lists are empty
    const Bytes both = with_tags(plain, "a.mpc", {AG4_TAG_APE2, AG4_TAG_ID3V1});
    same(both, "a.mpc", [](const Handle& h) { rules(h, "SecondaryTags = Leave"); put(h, AG4_FIELD_TITLE, "New"); }, [](const Handle& h) { put_in(h, ape_of(h), AG4_FIELD_TITLE, "New"); });
    same(both, "a.mpc", [](const Handle& h) { rules(h, "SecondaryTags = Remove"); put(h, AG4_FIELD_TITLE, "New"); }, [](const Handle& h) {
        put_in(h, ape_of(h), AG4_FIELD_TITLE, "New");
        REQUIRE(ag4_remove_tag(h.file, id3v1_of(h), nullptr) == AG4_OK);
    });
    // lists of the application
    same(plain, "a.mpc", [](const Handle& h) { rules(h, "Musepack.Write = Id3v2:create, Id3v1:create"); put(h, AG4_FIELD_TITLE, "New"); }, [](const Handle& h) {
        put_in(h, add(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "New");
        put_in(h, add(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "New");
    });
    const TagFile s(three, "a.mpc");
    CHECK(field(s.h, AG4_FIELD_TITLE) == "Old " + std::to_string(AG4_TAG_APE2));
    rules(s.h, "Musepack.Read = Id3v1");
    CHECK(field(s.h, AG4_FIELD_TITLE) == "Old " + std::to_string(AG4_TAG_ID3V1));
}

TEST_CASE("rules: the gain in the stream of a Musepack file is read where the list has it", "[tag-rules][musepack-write]") {
    const TagFile s(testsupport::mpcb::file("sv8_gain"), "a.mpc");
    const std::string stream = field(s.h, AG4_FIELD_REPLAYGAIN_TRACK);
    CHECK(stream != "<none>");
    put_in(s.h, add(s.h, AG4_TAG_APE2), AG4_FIELD_REPLAYGAIN_TRACK, "-1.00 dB");
    REQUIRE(good(try_save(s.h).status));
    CHECK(field(s.h, AG4_FIELD_REPLAYGAIN_TRACK) == "-1.00 dB");
    rules(s.h, "Musepack.Read = StreamGain, Ape");
    CHECK(field(s.h, AG4_FIELD_REPLAYGAIN_TRACK) == stream);
    rules(s.h, "Musepack.Read = Id3v2");
    CHECK(field(s.h, AG4_FIELD_REPLAYGAIN_TRACK) == "<none>");
}

TEST_CASE("rules: ID3v1 is cut with a warning, and a removal goes through every tag of the list", "[tag-rules][save]") {
    const Bytes both = with_tags(aac(), "a.aac", {AG4_TAG_APE2, AG4_TAG_ID3V1});
    const std::string wide = "A title of more than thirty characters";
    std::string said;
    same(both, "a.aac", [&](const Handle& h) { put(h, AG4_FIELD_TITLE, wide.c_str()); }, [&](const Handle& h) {
        put_in(h, ape_of(h), AG4_FIELD_TITLE, wide.c_str());
        put_in(h, id3v1_of(h), AG4_FIELD_TITLE, wide.substr(0, 30).c_str());
    }, &said);
    CHECK(has(said, "warning\tID3v1 Title"));
    CHECK_FALSE(has(said, "still holds"));
    same(both, "a.aac", [](const Handle& h) { put(h, AG4_FIELD_TITLE, nullptr); }, [](const Handle& h) {
        put_in(h, ape_of(h), AG4_FIELD_TITLE, nullptr);
        put_in(h, id3v1_of(h), AG4_FIELD_TITLE, nullptr);
    });
    // nothing to remove: no tag is made
    const Bytes now = saved(aac(), "a.aac", [](const Handle& h) { rules(h, "Aac.Write = Id3v2:create"); put(h, AG4_FIELD_TITLE, nullptr); }, &said);
    CHECK((now == aac()));
    CHECK(has(said, "there is nothing to remove"));
}

TEST_CASE("rules: the modes create, fallback and existing", "[tag-rules][save]") {
    const Bytes v1 = with_tags(aac(), "a.aac", {AG4_TAG_ID3V1});
    const auto by = [](const std::string& list) { return [list](const Handle& h) { rules(h, "Aac.Write = " + list); put(h, AG4_FIELD_TITLE, "New"); }; };
    same(v1, "a.aac", by("Id3v2:create, Id3v1"), [](const Handle& h) {
        put_in(h, add(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "New");
        put_in(h, id3v1_of(h), AG4_FIELD_TITLE, "New");
    });
    same(v1, "a.aac", by("Id3v2:fallback, Id3v1"), [](const Handle& h) { put_in(h, id3v1_of(h), AG4_FIELD_TITLE, "New"); });
    same(aac(), "a.aac", by("Id3v2:fallback, Ape:fallback"), [](const Handle& h) { put_in(h, add(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "New"); });
    same(aac(), "a.aac", by("Id3v2:fallback, Ape:create, Id3v1:create"), [](const Handle& h) {
        put_in(h, add(h, AG4_TAG_APE2), AG4_FIELD_TITLE, "New");
        put_in(h, add(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "New");
    });
    const TagFile s(aac(), "a.aac");
    by("Id3v2, Ape")(s.h);
    const Saved r = try_save(s.h);
    CHECK(r.status == AG4_UNSUPPORTED);
    CHECK(has(r.message, "Aac.Write (Id3v2:existing, Ape:existing) takes the field Title"));
    CHECK((s.contents() == aac()));
}

TEST_CASE("rules: a list without a tag makes the general fields read-only", "[tag-rules][save]") {
    const TagFile s(with_tags(aac(), "a.aac", {AG4_TAG_APE2}), "a.aac");
    rules(s.h, "Aac.Write = None");
    CHECK(ag4_set_field(s.h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_remove_field(s.h.file, AG4_FIELD_TITLE, nullptr) == AG4_UNSUPPORTED);
    rules(s.h, "");
    put(s.h, AG4_FIELD_TITLE, "New");
    rules(s.h, "Aac.Write = None");   // the rules of the save count
    CHECK(try_save(s.h).status == AG4_UNSUPPORTED);
    rules(s.h, "");
    CHECK(good(try_save(s.h).status));
    CHECK(field(s.h, AG4_FIELD_TITLE) == "New");
}

TEST_CASE("rules: a field without a place in one tag goes into the others, and without any the save fails", "[tag-rules][save]") {
    const Bytes both = with_tags(aac(), "a.aac", {AG4_TAG_APE2, AG4_TAG_ID3V1});
    same(both, "a.aac", [](const Handle& h) { put(h, AG4_FIELD_COMPOSER, "C"); }, [](const Handle& h) { put_in(h, ape_of(h), AG4_FIELD_COMPOSER, "C"); });
    const Bytes last = with_tags(aac(), "a.aac", {AG4_TAG_ID3V1});
    const TagFile s(last, "a.aac");
    put(s.h, AG4_FIELD_TITLE, "New");
    put(s.h, AG4_FIELD_RATING, "5");
    const Saved r = try_save(s.h);
    CHECK(r.status == AG4_UNSUPPORTED);
    CHECK(has(r.message, "Rating"));
    CHECK((s.contents() == last));
}

TEST_CASE("rules: a rating goes 1:1 into every tag that can hold it; a tag that cannot is left out with a warning", "[tag-rules][save][rating]") {
    const Bytes three = with_tags(aac(), "a.aac", {AG4_TAG_ID3V2_3, AG4_TAG_APE2, AG4_TAG_ID3V1});
    const auto rate = [&](const char* value) {
        const TagFile s(three, "a.aac");
        rules(s.h, "Aac.Write = Id3v2, Ape, Id3v1");
        put(s.h, AG4_FIELD_RATING, value);
        const Saved r = try_save(s.h);
        CHECK(good(r.status));
        return std::pair<std::string, std::string>(field(s.h, AG4_FIELD_RATING), field_in(s.h, ape_of(s.h), AG4_FIELD_RATING));
    };
    CHECK(rate("196") == std::pair<std::string, std::string>("196", "196"));
    CHECK(rate("4.5") == std::pair<std::string, std::string>("4.5", "4.5"));   // POPM holds no such number: the APE tag alone
}

TEST_CASE("rules: Remove takes a tag away, and what only it holds moves", "[tag-rules][save][remove]") {
    const Bytes three = with_tags(aac(), "a.aac", {AG4_TAG_ID3V2_3, AG4_TAG_APE2, AG4_TAG_ID3V1}, [](const Handle& h, int32_t type, int64_t id) {
        if (type == AG4_TAG_APE2) {
            put_in(h, id, AG4_FIELD_COMPOSER, "Composer");
            int64_t item = 0;
            REQUIRE(ag4_set_item_text(h.file, id, "Shelf", nullptr, nullptr, "7", &item, nullptr) == AG4_OK);
        }
        if (type == AG4_TAG_ID3V1) put_in(h, id, AG4_FIELD_ALBUM, "Album");
    });
    std::string said;
    same(three, "a.aac", [](const Handle& h) { rules(h, "Aac.Write = Id3v2:create\nAac.Remove = Ape, Id3v1"); put(h, AG4_FIELD_ARTIST, "New"); }, [](const Handle& h) {
        const int64_t v2 = tag_of(h, {AG4_TAG_ID3V2_3});
        put_in(h, v2, AG4_FIELD_ARTIST, "New");
        put_in(h, v2, AG4_FIELD_ALBUM, "Album");
        put_in(h, v2, AG4_FIELD_COMPOSER, "Composer");
        REQUIRE(ag4_remove_tag(h.file, ape_of(h), nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag(h.file, id3v1_of(h), nullptr) == AG4_OK);
    }, &said);
    CHECK(has(said, "warning\tthe APE tag was removed, and with it 1 item that is no general field"));
    CHECK(has(said, "info\tthe ID3v1 tag was removed"));

    // the moved values make the tag that takes them, also when the set itself only removes a field
    const Bytes v1 = with_tags(aac(), "a.aac", {AG4_TAG_ID3V1});
    same(v1, "a.aac", [](const Handle& h) { rules(h, "Aac.Write = Id3v2:create\nAac.Remove = Id3v1"); put(h, AG4_FIELD_ALBUM, nullptr); }, [](const Handle& h) {
        put_in(h, add(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "Old 1");
        REQUIRE(ag4_remove_tag(h.file, id3v1_of(h), nullptr) == AG4_OK);
    });

    // X1: a save of calls per tag alone removes nothing; X2: a tag the set changes stays
    same(three, "a.aac", [](const Handle& h) { rules(h, "Aac.Remove = Ape"); put_in(h, id3v1_of(h), AG4_FIELD_ARTIST, "New"); }, [](const Handle& h) { put_in(h, id3v1_of(h), AG4_FIELD_ARTIST, "New"); });
    same(three, "a.aac", [](const Handle& h) { rules(h, "Aac.Write = Id3v2\nAac.Remove = Ape"); put_in(h, ape_of(h), AG4_FIELD_ARTIST, "Kept"); put(h, AG4_FIELD_ALBUM, "New"); }, [](const Handle& h) {
        put_in(h, ape_of(h), AG4_FIELD_ARTIST, "Kept");
        put_in(h, tag_of(h, {AG4_TAG_ID3V2_3}), AG4_FIELD_ALBUM, "New");
    }, &said);
    CHECK(has(said, "the APE tag was not removed: the set changes it per tag"));
}

TEST_CASE("rules: a save that leaves another value to be read says so", "[tag-rules][save]") {
    const Bytes both = with_tags(aac(), "a.aac", {AG4_TAG_APE2, AG4_TAG_ID3V1});
    std::string said;
    (void)saved(both, "a.aac", [](const Handle& h) { rules(h, "Aac.Write = Id3v1"); put(h, AG4_FIELD_TITLE, "New"); }, &said);
    CHECK(has(said, "warning\tthe APE tag still holds Title, and the field is read from there"));
    (void)saved(both, "a.aac", [](const Handle& h) { rules(h, "Aac.Read = Id3v1\nAac.Write = Id3v1"); put(h, AG4_FIELD_TITLE, "New"); }, &said);
    CHECK_FALSE(has(said, "still holds"));
    (void)saved(both, "a.aac", [](const Handle& h) { rules(h, "Aac.Write = Id3v1"); put(h, AG4_FIELD_TITLE, nullptr); }, &said);
    CHECK(has(said, "the APE tag still holds Title"));
}

TEST_CASE("rules: with calls per tag the later call wins, a removed tag is none and a new one is", "[tag-rules][save][mixed]") {
    const Bytes ape = with_tags(aac(), "a.aac", {AG4_TAG_APE2});
    const auto title = [](const Handle& h) { return tag_field(h, ape_of(h), AG4_FIELD_TITLE); };
    const auto after = [&](const Calls& calls) {
        const TagFile s(ape, "a.aac");
        calls(s.h);
        REQUIRE(good(try_save(s.h).status));
        return title(s.h);
    };
    CHECK(after([](const Handle& h) { put(h, AG4_FIELD_TITLE, "Field"); put_in(h, ape_of(h), AG4_FIELD_TITLE, "Tag"); }) == "Tag");
    CHECK(after([](const Handle& h) { put_in(h, ape_of(h), AG4_FIELD_TITLE, "Tag"); put(h, AG4_FIELD_TITLE, "Field"); }) == "Field");
    same(ape, "a.aac", [](const Handle& h) { REQUIRE(ag4_remove_tag(h.file, ape_of(h), nullptr) == AG4_OK); put(h, AG4_FIELD_TITLE, "New"); }, [](const Handle& h) {
        REQUIRE(ag4_remove_tag(h.file, ape_of(h), nullptr) == AG4_OK);
        put_in(h, add(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "New");
    });
    same(aac(), "a.aac", [](const Handle& h) { (void)add(h, AG4_TAG_APE2); put(h, AG4_FIELD_TITLE, "New"); }, [](const Handle& h) { put_in(h, add(h, AG4_TAG_APE2), AG4_FIELD_TITLE, "New"); });
}

TEST_CASE("rules: an ID3v2 tag that loses its last field goes, and an appended one keeps its footer", "[tag-rules][save]") {
    using testsupport::aacb::TagSpec;
    const Bytes v2 = with_tags(aac(), "a.aac", {AG4_TAG_ID3V2_3});
    same(v2, "a.aac", [](const Handle& h) { put(h, AG4_FIELD_TITLE, nullptr); }, [](const Handle& h) { put_in(h, tag_of(h, {AG4_TAG_ID3V2_3}), AG4_FIELD_TITLE, nullptr); });
    testsupport::aacb::Params p;
    p.back = {TagSpec::id3v2(4, 0, true)};
    const Bytes appended = testsupport::aacb::build(p).bytes;
    same(appended, "a.aac", [](const Handle& h) { put(h, AG4_FIELD_ARTIST, "New"); }, [](const Handle& h) { put_in(h, tag_of(h, {AG4_TAG_ID3V2_4}), AG4_FIELD_ARTIST, "New"); });
}

TEST_CASE("rules: of two tags of a kind the one the field is read from is written", "[tag-rules][save]") {
    using testsupport::aacb::TagSpec;
    testsupport::aacb::Params p;
    p.front = {TagSpec::id3v2(4)};
    p.back = {TagSpec::id3v2(4, 0, true)};
    const Bytes two = testsupport::aacb::build(p).bytes;
    std::string said;
    same(two, "a.aac", [](const Handle& h) { put(h, AG4_FIELD_TITLE, "New"); }, [&](const Handle& h) {
        int64_t id = 0;
        REQUIRE(ag4_get_field_tag(h.file, AG4_FIELD_TITLE, &id, nullptr) == AG4_OK);
        put_in(h, id, AG4_FIELD_TITLE, "New");
    }, &said);
    CHECK(has(said, "info\tanother ID3v2 tag holds Title too: it was not changed"));
}

TEST_CASE("rules: a damaged tag of the list refuses the save, nothing is written", "[tag-rules][save]") {
    const TagFile s(asf("damaged"), "a.wma");
    put(s.h, AG4_FIELD_ALBUM, "x");
    CHECK(try_save(s.h).status == AG4_UNSUPPORTED);
    CHECK((s.contents() == asf("damaged")));
}

TEST_CASE("rules: a list in a FLAC file reaches the tags around the stream too", "[tag-rules][save][flac]") {
    const Bytes both = with_tags(flac(), "a.flac", {AG4_TAG_VORBIS_COMMENT, AG4_TAG_ID3V2_3, AG4_TAG_ID3V1});
    same(both, "a.flac", [](const Handle& h) { rules(h, "Flac.Write = VorbisComment, Id3v2, Id3v1"); put(h, AG4_FIELD_TITLE, "New"); }, [](const Handle& h) {
        for (const int32_t type : {AG4_TAG_VORBIS_COMMENT, AG4_TAG_ID3V2_3, AG4_TAG_ID3V1}) put_in(h, tag_of(h, {type}), AG4_FIELD_TITLE, "New");
    });
    same(both, "a.flac", [](const Handle& h) { rules(h, "Flac.Remove = Id3v2, Id3v1"); put(h, AG4_FIELD_TITLE, "New"); }, [](const Handle& h) {
        put_in(h, tag_of(h, {AG4_TAG_VORBIS_COMMENT}), AG4_FIELD_TITLE, "New");
        for (const int32_t type : {AG4_TAG_ID3V2_3, AG4_TAG_ID3V1}) REQUIRE(ag4_remove_tag(h.file, tag_of(h, {type}), nullptr) == AG4_OK);
    });
}

TEST_CASE("rules: a list in an MP3 file, APE alone and the ID3v2 tag at the end", "[tag-rules][save][mpeg]") {
    const Bytes all = with_tags(writecheck::audio_10000(), "a.mp3", {AG4_TAG_ID3V2_3, AG4_TAG_ID3V1});
    same(all, "a.mp3", [](const Handle& h) { rules(h, "Mp3.Write = Ape:create\nMp3.Remove = Id3v2, Id3v1"); put(h, AG4_FIELD_ARTIST, "New"); }, [](const Handle& h) {
        const int64_t ape = add(h, AG4_TAG_APE2);
        put_in(h, ape, AG4_FIELD_ARTIST, "New");
        put_in(h, ape, AG4_FIELD_TITLE, "Old 3");
        REQUIRE(ag4_remove_tag(h.file, tag_of(h, {AG4_TAG_ID3V2_3}), nullptr) == AG4_OK);
        REQUIRE(ag4_remove_tag(h.file, id3v1_of(h), nullptr) == AG4_OK);
    });
    Bytes appended = writecheck::audio_10000();   // an ID3v2.4 tag with a footer behind the audio
    const Bytes body = id3v2_builder::frame("TIT2", id3v2_builder::b({0, 'O', 'l', 'd'}), 0, 4);
    Bytes footer = id3v2_builder::tag_bytes(4, 0x10, body);
    footer.resize(10);
    footer[0] = std::byte{'3'};
    footer[1] = std::byte{'D'};
    footer[2] = std::byte{'I'};
    const Bytes tag = id3v2_builder::tag_bytes(4, 0x10, body, 0, footer);
    appended.insert(appended.end(), tag.begin(), tag.end());
    for (const char* value : {"New", static_cast<const char*>(nullptr)})
        same(appended, "a.mp3", [&](const Handle& h) { rules(h, "Mp3.Write = Id3v2"); put(h, AG4_FIELD_TITLE, value); }, [&](const Handle& h) { put_in(h, tag_of(h, {AG4_TAG_ID3V2_4}), AG4_FIELD_TITLE, value); });
}

TEST_CASE("rules: in Monkey's Audio and WavPack files the list that says the default writes the same file", "[tag-rules][save][ape]") {
    for (const auto& [name, group, plain] : {std::tuple{"a.ape", "Ape", monkeys()}, std::tuple{"a.wv", "WavPack", wavpack()}})
        for (unsigned tags = 0; tags < 8; ++tags) {
            const Bytes input = saved(plain, name, [&](const Handle& h) {
                if (tags & 1) put_in(h, add(h, AG4_TAG_APE2), AG4_FIELD_TITLE, "Old");
                if (tags & 2) put_in(h, add(h, AG4_TAG_ID3V1), AG4_FIELD_ALBUM, "Old");
                if (tags & 4) put_in(h, add(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "Old");
            });
            for (const bool sync : {true, false}) {
                INFO(name << " " << tags << (sync ? " sync" : " leave"));
                const auto edit = [](const Handle& h) {
                    put(h, AG4_FIELD_TITLE, "A title of more than thirty characters");
                    put(h, AG4_FIELD_ALBUM, nullptr);
                    put(h, AG4_FIELD_DATE, nullptr);
                    put(h, AG4_FIELD_YEAR, "2001");
                    put(h, AG4_FIELD_GENRE, "No genre of ID3v1");
                };
                same(input, name, [&](const Handle& h) { rules(h, std::string(group) + ".Write = Ape:create" + (sync ? ", Id3v1" : "")); edit(h); },
                     [&](const Handle& h) { rules(h, sync ? "" : "SecondaryTags = Leave"); edit(h); });
            }
        }
}

TEST_CASE("rules: a removal goes through every tag of a kind", "[tag-rules][save]") {
    using testsupport::aacb::TagSpec;
    testsupport::aacb::Params p;
    p.front = {TagSpec::id3v2(4)};
    p.back = {TagSpec::id3v2(4, 0, true)};
    const TagFile s(testsupport::aacb::build(p).bytes, "a.aac");
    REQUIRE(field(s.h, AG4_FIELD_TITLE) != "<none>");
    put(s.h, AG4_FIELD_TITLE, nullptr);
    REQUIRE(good(try_save(s.h).status));
    CHECK(field(s.h, AG4_FIELD_TITLE) == "<none>");
}

TEST_CASE("rules: lists in WAV and AIFF files", "[tag-rules][save][wav][aiff]") {
    struct Form {
        std::string group, inner, name;
        int32_t type;
        Bytes plain;
    };
    for (const Form& f : {Form{"Wav", "Info", "a.wav", AG4_TAG_RIFF_INFO, wave()}, Form{"Aiff", "AiffText", "a.aiff", AG4_TAG_AIFF_TEXT, aiff()}}) {
        INFO(f.group);
        const auto chunk = [](const Handle& h) { return tag_of(h, {AG4_TAG_ID3V2_IN_CONTAINER}); };
        const auto inner = [&](const Handle& h) { return tag_of(h, {f.type}); };
        const Bytes both = with_tags(f.plain, f.name, {f.type, AG4_TAG_ID3V2_3});
        same(both, f.name, [&](const Handle& h) { rules(h, f.group + ".Write = " + f.inner + ", Id3v2Chunk"); put(h, AG4_FIELD_TITLE, "New"); }, [&](const Handle& h) {
            put_in(h, inner(h), AG4_FIELD_TITLE, "New");
            put_in(h, chunk(h), AG4_FIELD_TITLE, "New");
        });
        // Remove: what only the text holds moves into the chunk
        const Bytes text = with_tags(f.plain, f.name, {f.type});
        same(text, f.name, [&](const Handle& h) { rules(h, f.group + ".Write = Id3v2Chunk:create\n" + f.group + ".Remove = " + f.inner); put(h, AG4_FIELD_ALBUM, "Album"); }, [&](const Handle& h) {
            const int64_t id = add(h, AG4_TAG_ID3V2_3);
            put_in(h, id, AG4_FIELD_ALBUM, "Album");
            put_in(h, id, AG4_FIELD_TITLE, ("Old " + std::to_string(f.type)).c_str());
            REQUIRE(ag4_remove_tag(h.file, inner(h), nullptr) == AG4_OK);
        });
        // a value the text cannot hold is left out there
        std::string said;
        same(both, f.name, [&](const Handle& h) { rules(h, f.group + ".Write = " + f.inner + ", Id3v2Chunk"); put(h, AG4_FIELD_TITLE, "\xE2\x9C\x93"); }, [&](const Handle& h) {
            put_in(h, inner(h), AG4_FIELD_TITLE, nullptr);
            put_in(h, chunk(h), AG4_FIELD_TITLE, "\xE2\x9C\x93");
        }, &said);
        CHECK(has(said, "cannot hold the value of Title"));
        // a Remove list alone: the text while it holds the values, else the chunk
        same(with_tags(text, f.name, {AG4_TAG_ID3V1}), f.name, [&](const Handle& h) { rules(h, f.group + ".Remove = Id3v1"); put(h, AG4_FIELD_ARTIST, "New"); }, [&](const Handle& h) {
            put_in(h, inner(h), AG4_FIELD_ARTIST, "New");
            REQUIRE(ag4_remove_tag(h.file, id3v1_of(h), nullptr) == AG4_OK);
        });
        same(text, f.name, [&](const Handle& h) { rules(h, f.group + ".Remove = " + f.inner); put(h, AG4_FIELD_TITLE, "New"); }, [&](const Handle& h) {
            put_in(h, add(h, AG4_TAG_ID3V2_3), AG4_FIELD_TITLE, "New");
            REQUIRE(ag4_remove_tag(h.file, inner(h), nullptr) == AG4_OK);
        });
        // the front tag is written where it is, and none is made
        const Bytes front = [&] {
            Bytes b = writecheck::id3v2_tag(200);
            b.insert(b.end(), f.plain.begin(), f.plain.end());
            return b;
        }();
        same(front, f.name, [&](const Handle& h) { rules(h, f.group + ".Write = Id3v2"); put(h, AG4_FIELD_TITLE, "New"); }, [&](const Handle& h) { put_in(h, tag_of(h, {AG4_TAG_ID3V2_3}), AG4_FIELD_TITLE, "New"); });
        ag4_config* c = nullptr;
        REQUIRE(ag4_config_create(&c, nullptr) == AG4_OK);
        ag4_error* e = nullptr;
        CHECK(ag4_config_load(c, (f.group + ".Write = Id3v2:create").c_str(), -1, &e) == AG4_INVALID_ARGUMENT);
        CHECK(has(message_of(e), "Id3v2Chunk"));
        ag4_config_free(c);
    }
}

TEST_CASE("rules: the profiles of docs/profiles load", "[tag-rules]") {
    for (const char* name : {"id3v2-only", "old-players", "ape-only", "native-only", "mp3tag-names"}) {
        std::ifstream in(std::string(AG4_TEST_DATA_DIR) + "/../../docs/profiles/" + name + ".txt", std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        INFO(name);
        REQUIRE_FALSE(text.empty());
        const Config c(text);
    }
}

TEST_CASE("rules: Ogg writes the comment, and the tags around the pages by a list", "[tag-rules][save][ogg]") {
    for (const char* name : {"vorbis", "opus", "speex", "flac"}) {
        INFO(name);
        same(ogg(name), "a.ogg", [](const Handle& h) { put(h, AG4_FIELD_TITLE, "New"); put(h, AG4_FIELD_ALBUM, nullptr); }, [](const Handle& h) {
            const int64_t c = tag_of(h, {AG4_TAG_VORBIS_COMMENT});
            put_in(h, c, AG4_FIELD_TITLE, "New");
            put_in(h, c, AG4_FIELD_ALBUM, nullptr);
        });
        same(ogg(name), "a.ogg", [](const Handle& h) { rules(h, "Ogg.Write = VorbisComment, Id3v1:create"); put(h, AG4_FIELD_TITLE, "New"); }, [](const Handle& h) {
            put_in(h, tag_of(h, {AG4_TAG_VORBIS_COMMENT}), AG4_FIELD_TITLE, "New");
            put_in(h, add(h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "New");
        });
    }
}

TEST_CASE("rules: ASF puts each field into the object that has a place for it", "[tag-rules][save][asf]") {
    same(asf("plain"), "a.wma", [](const Handle& h) { put(h, AG4_FIELD_TITLE, "New"); put(h, AG4_FIELD_ALBUM, "Album"); }, [](const Handle& h) {
        const auto of = [&](int32_t type) {
            const int64_t t = tag_of(h, {type});
            return t ? t : add(h, type);
        };
        put_in(h, of(AG4_TAG_ASF_CONTENT), AG4_FIELD_TITLE, "New");
        const int64_t extended = of(AG4_TAG_ASF_EXTENDED);
        put_in(h, extended, AG4_FIELD_TITLE, "New");
        put_in(h, extended, AG4_FIELD_ALBUM, "Album");
    });
    const TagFile s(asf("plain"), "a.wma");
    put(s.h, AG4_FIELD_COMPILATION, "maybe");
    CHECK(try_save(s.h).status == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK((s.contents() == asf("plain")));
}

TEST_CASE("rules: a picture of the same set is written beside a field, and its bytes stay the caller's", "[tag-rules][save][mixed][picture]") {
    const Bytes cover = pictest::image("bilevel.png");
    const Bytes with_ilst = with_tags(plain_mp4(), "a.m4a", {AG4_TAG_MP4_ILST});
    const auto picture = [&](const Handle& h) {
        REQUIRE(ag4_add_picture(h.file, tag_of(h, {AG4_TAG_MP4_ILST}), AG4_PICTURE_FRONT_COVER, "", reinterpret_cast<const uint8_t*>(cover.data()), static_cast<int32_t>(cover.size()), nullptr, nullptr) == AG4_OK);
    };
    same(with_ilst, "a.m4a", [&](const Handle& h) { picture(h); put(h, AG4_FIELD_TITLE, "New"); }, [&](const Handle& h) { picture(h); put_in(h, tag_of(h, {AG4_TAG_MP4_ILST}), AG4_FIELD_TITLE, "New"); });
}

TEST_CASE("rules: MP4 writes every kind of metadata the movie holds, else makes iTunes metadata", "[tag-rules][save][mp4]") {
    const Bytes& plain = plain_mp4();
    same(plain, "a.m4a", [](const Handle& h) { put(h, AG4_FIELD_TITLE, "New"); }, [](const Handle& h) { put_in(h, add(h, AG4_TAG_MP4_ILST), AG4_FIELD_TITLE, "New"); });
    const Bytes many = with_tags(plain, "a.m4a", {AG4_TAG_MP4_ILST, AG4_TAG_MP4_MDTA, AG4_TAG_MP4_UDTA, AG4_TAG_3GPP_ASSET});
    const auto each = [](const Handle& h, const char* value) {
        for (const int32_t type : {AG4_TAG_MP4_ILST, AG4_TAG_MP4_MDTA, AG4_TAG_MP4_UDTA, AG4_TAG_3GPP_ASSET}) put_in(h, tag_of(h, {type}), AG4_FIELD_TITLE, value);
    };
    same(many, "a.m4a", [](const Handle& h) { put(h, AG4_FIELD_TITLE, "New"); }, [&](const Handle& h) { each(h, "New"); });
    same(many, "a.m4a", [](const Handle& h) { put(h, AG4_FIELD_TITLE, nullptr); }, [&](const Handle& h) { each(h, nullptr); });
    const Bytes mdta = with_tags(plain, "a.m4a", {AG4_TAG_MP4_MDTA});
    same(mdta, "a.m4a", [](const Handle& h) { put(h, AG4_FIELD_TITLE, "New"); }, [](const Handle& h) { put_in(h, tag_of(h, {AG4_TAG_MP4_MDTA}), AG4_FIELD_TITLE, "New"); });
    same(many, "a.m4a", [](const Handle& h) { rules(h, "Mp4.Write = Ilst\nMp4.Remove = Mdta, Udta, Gpp3"); put(h, AG4_FIELD_TITLE, "New"); }, [](const Handle& h) {
        put_in(h, tag_of(h, {AG4_TAG_MP4_ILST}), AG4_FIELD_TITLE, "New");
        for (const int32_t type : {AG4_TAG_MP4_MDTA, AG4_TAG_MP4_UDTA, AG4_TAG_3GPP_ASSET}) REQUIRE(ag4_remove_tag(h.file, tag_of(h, {type}), nullptr) == AG4_OK);
    });
}

TEST_CASE("rules: a value one tag cannot hold is left out there, and fails where it is the only one", "[tag-rules][save][mp4]") {
    const Bytes two = with_tags(plain_mp4(), "a.m4a", {AG4_TAG_MP4_ILST, AG4_TAG_MP4_MDTA}, [](const Handle& h, int32_t, int64_t id) { put_in(h, id, AG4_FIELD_TRACK, "3"); });
    std::string said;
    same(two, "a.m4a", [](const Handle& h) { put(h, AG4_FIELD_TRACK, "A1"); }, [](const Handle& h) {
        put_in(h, tag_of(h, {AG4_TAG_MP4_ILST}), AG4_FIELD_TRACK, nullptr);
        put_in(h, tag_of(h, {AG4_TAG_MP4_MDTA}), AG4_FIELD_TRACK, "A1");
    }, &said);
    CHECK(has(said, "warning\tthe iTunes metadata (ilst) cannot hold the value of Track"));
    const TagFile s(two, "a.m4a");
    rules(s.h, "Mp4.Write = Ilst");
    put(s.h, AG4_FIELD_TRACK, "A1");
    CHECK(try_save(s.h).status == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK((s.contents() == two));
}

namespace {

// The rules written down a second time, by the design alone, over the calls of the C API: what each random set must come to.  One tag of a kind, no removed tag.
struct Kind {
    const char* name;
    int32_t type;                    // what ag4_add_tag takes
    std::vector<int32_t> types;      // what the reader calls it
};
struct Random {
    std::string group, file;
    std::vector<Kind> kinds;
};

bool takes(const Bytes& input, const std::string& file, const Kind& k, bool there, int32_t f, const char* value) {   // the call per tag answers
    const TagFile s(input, file);
    const int64_t id = there ? tag_of(s.h, k.types) : add(s.h, k.type);
    if (ag4_set_tag_field(s.h.file, id, f, value, nullptr) != AG4_OK) return false;
    return true;
}

}  // namespace

TEST_CASE("rules: random lists over random tags give the file of the calls per tag they stand for", "[tag-rules][save][random]") {
    const std::vector<int32_t> v2{AG4_TAG_ID3V2_2, AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4}, ape{AG4_TAG_APE1, AG4_TAG_APE2};
    const std::vector<Kind> around{{"Id3v2", AG4_TAG_ID3V2_3, v2}, {"Ape", AG4_TAG_APE2, ape}, {"Id3v1", AG4_TAG_ID3V1, {AG4_TAG_ID3V1}}};
    const auto with = [&](std::vector<Kind> inner) {
        inner.insert(inner.end(), around.begin(), around.end());
        return inner;
    };
    std::vector<std::pair<Random, Bytes>> formats = {
        {{"Mp3", "a.mp3", around}, writecheck::audio_10000()},
        {{"Flac", "a.flac", with({{"VorbisComment", AG4_TAG_VORBIS_COMMENT, {AG4_TAG_VORBIS_COMMENT}}})}, flac()},
        {{"Ape", "a.ape", around}, monkeys()},
        {{"WavPack", "a.wv", around}, wavpack()},
        {{"Aac", "a.aac", around}, aac()},
        {{"Tta", "a.tta", around}, tta()},
        {{"Musepack", "a.mpc", around}, musepack()},
        {{"Musepack", "b.mpc", around}, musepack7()},
        {{"Ogg", "a.ogg", with({{"VorbisComment", 0, {AG4_TAG_VORBIS_COMMENT}}})}, ogg("vorbis")},
        {{"Asf", "a.wma", with({{"AsfContent", AG4_TAG_ASF_CONTENT, {AG4_TAG_ASF_CONTENT}}, {"AsfExtended", AG4_TAG_ASF_EXTENDED, {AG4_TAG_ASF_EXTENDED}}, {"AsfLibrary", AG4_TAG_ASF_METADATA_LIBRARY, {AG4_TAG_ASF_METADATA_LIBRARY}}})},
         asf("plain")},
        {{"Mp4", "a.m4a", with({{"Ilst", AG4_TAG_MP4_ILST, {AG4_TAG_MP4_ILST}}, {"Mdta", AG4_TAG_MP4_MDTA, {AG4_TAG_MP4_MDTA}}, {"Udta", AG4_TAG_MP4_UDTA, {AG4_TAG_MP4_UDTA}}, {"Gpp3", AG4_TAG_3GPP_ASSET, {AG4_TAG_3GPP_ASSET}}})}, plain_mp4()},
    };
    std::mt19937 rng(20261227);
    const auto draw = [&](uint32_t n) { return static_cast<uint32_t>(rng() % n); };
    const int32_t fields[] = {AG4_FIELD_TITLE, AG4_FIELD_ARTIST, AG4_FIELD_ALBUM, AG4_FIELD_GENRE, AG4_FIELD_COMPOSER, AG4_FIELD_TRACK};
    const char* values[] = {"One", "Two words", "Pop", "7", "A short one"};
    size_t written = 0, refused = 0;
    const Kind chunk{"Id3v2Chunk", AG4_TAG_ID3V2_3, {AG4_TAG_ID3V2_IN_CONTAINER}};
    const std::vector<std::pair<Random, Bytes>> forms = {
        {{"Wav", "a.wav", {{"Info", AG4_TAG_RIFF_INFO, {AG4_TAG_RIFF_INFO}}, chunk, around[1], around[2]}}, wave()},
        {{"Aiff", "a.aiff", {{"AiffText", AG4_TAG_AIFF_TEXT, {AG4_TAG_AIFF_TEXT}}, chunk, around[1], around[2]}}, aiff()},
    };
    formats.insert(formats.end(), forms.begin(), forms.end());
    for (const auto& [format, plain] : formats)
        for (int round = 0; round < 30; ++round) {
            // the tags the file holds
            const TagFile seed(plain, format.file);
            std::vector<bool> there;
            for (const Kind& k : format.kinds) {
                bool is = tag_of(seed.h, k.types) != 0;
                if (!is && draw(2) == 0) {
                    const int64_t id = add(seed.h, k.type);
                    put_in(seed.h, id, AG4_FIELD_TITLE, "Old");
                    is = true;
                }
                there.push_back(is);
            }
            REQUIRE(good(try_save(seed.h).status));
            const Bytes input = seed.contents();
            // a list in random order
            std::vector<size_t> order(format.kinds.size());
            for (size_t i = 0; i < order.size(); ++i) order[i] = i;
            for (size_t i = order.size(); i > 1; --i) std::swap(order[i - 1], order[draw(static_cast<uint32_t>(i))]);
            order.resize(1 + draw(static_cast<uint32_t>(order.size())));
            std::string list;
            std::vector<uint32_t> modes;
            for (const size_t i : order) {
                modes.push_back(draw(3));
                list += (list.empty() ? "" : ", ") + std::string(format.kinds[i].name) + (modes.back() == 0 ? "" : modes.back() == 1 ? ":create" : ":fallback");
            }
            // the fields: a value or a removal each
            std::vector<std::pair<int32_t, const char*>> set;
            for (const int32_t f : fields)
                if (draw(3) == 0) {
                    const uint32_t v = draw(6);
                    set.emplace_back(f, f == AG4_FIELD_TRACK ? (v < 5 ? "7" : nullptr) : v < 5 ? values[v] : nullptr);
                }
            if (set.empty()) set.emplace_back(AG4_FIELD_TITLE, "New");
            // what they come to
            std::map<std::tuple<size_t, int32_t, std::string>, bool> asked;
            const auto place = [&](size_t i, int32_t f, const char* v) {
                const auto [at, fresh] = asked.try_emplace({i, f, v ? v : "7"}, false);
                if (fresh) at->second = takes(input, format.file, format.kinds[i], there[i], f, v ? v : "7");
                return at->second;
            };
            std::vector<bool> made(format.kinds.size(), false);
            bool any = false;
            for (const size_t i : order) any = any || there[i];
            const auto useful = [&](size_t i) { return std::any_of(set.begin(), set.end(), [&](const auto& s) { return s.second && place(i, s.first, s.second); }); };
            for (size_t n = 0; n < order.size(); ++n)
                if (!there[order[n]] && modes[n] == 1 && useful(order[n])) made[order[n]] = any = true;
            for (size_t n = 0; n < order.size() && !any; ++n)
                if (modes[n] == 2 && useful(order[n])) made[order[n]] = any = true;
            bool fails = false;
            for (const auto& [f, v] : set)
                if (v) fails = fails || std::none_of(order.begin(), order.end(), [&, f = f, v = v](size_t i) { return (there[i] || made[i]) && place(i, f, v); });
            INFO(format.group << ".Write = " << list << ", round " << round);
            const TagFile s(input, format.file);
            rules(s.h, format.group + ".Write = " + list);
            for (const auto& [f, v] : set) put(s.h, f, v);
            const Saved r = try_save(s.h);
            INFO(r.message);
            if (fails) {
                CHECK((r.status == AG4_UNSUPPORTED || r.status == AG4_VALUE_NOT_REPRESENTABLE));
                CHECK((s.contents() == input));
                ++refused;
                continue;
            }
            REQUIRE(good(r.status));
            const TagFile t(input, format.file);
            for (const size_t i : order) {
                if (!there[i] && !made[i]) continue;
                const int64_t id = there[i] ? tag_of(t.h, format.kinds[i].types) : add(t.h, format.kinds[i].type);
                for (const auto& [f, v] : set)
                    if (there[i] || place(i, f, v)) {   // a value the tag cannot hold leaves no old one behind
                        if (place(i, f, v)) put_in(t.h, id, f, v);
                        else if (place(i, f, nullptr) || (v && f == AG4_FIELD_GENRE)) (void)ag4_remove_tag_field(t.h.file, id, f, nullptr);
                    }
            }
            REQUIRE(good(try_save(t.h).status));
            const Bytes a = s.contents(), b = t.contents();
            const auto at = std::mismatch(a.begin(), a.end(), b.begin(), b.end()).first - a.begin();
            INFO(a.size() << " and " << b.size() << " bytes, the first difference at " << at);
            CHECK((a == b));
            ++written;
        }
    CHECK(written > 60);
    CHECK(refused > 5);
}
