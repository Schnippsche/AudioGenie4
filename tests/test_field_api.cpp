// SPDX-License-Identifier: LGPL-2.1-or-later
// ag4_get_field, ag4_get_field_count, ag4_get_field_value.  The values of the fixtures as mutagen 1.48.1 reads them (M2.3); the synthetic
// tags are built by hand from the ID3v2 and ID3v1 specifications.
#include "catch2/catch_amalgamated.hpp"

#include "support/id3v2_builder.hpp"
#include "support/memory_io.hpp"
#include "support/mpeg_builder.hpp"

#include <ag4/ag4.h>

#include <functional>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

using namespace testsupport;
namespace mb = testsupport::mpegb;
namespace ib = id3v2_builder;

namespace {

struct Handle {
    ag4_file* file = nullptr;
    ~Handle() { ag4_close(file); }
};

std::string fixture_path(const std::string& name) { return std::string(AG4_TEST_DATA_DIR) + "/mp3/" + name; }

// The value through the size query, or "<status>" if the call fails.
std::string field(const ag4_file* f, int32_t id) {
    int32_t needed = 0;
    const ag4_status s = ag4_get_field(f, id, nullptr, 0, &needed, nullptr);
    if (s != AG4_OK) return "<" + std::to_string(s) + ">";
    std::string v(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_field(f, id, v.data(), needed, &needed, nullptr) == AG4_OK);
    v.resize(static_cast<size_t>(needed) - 1);
    return v;
}

std::vector<std::string> values(const ag4_file* f, int32_t id) {
    int32_t count = -1;
    REQUIRE(ag4_get_field_count(f, id, &count, nullptr) == AG4_OK);
    std::vector<std::string> out;
    for (int32_t i = 0; i < count; ++i) {
        int32_t needed = 0;
        REQUIRE(ag4_get_field_value(f, id, i, nullptr, 0, &needed, nullptr) == AG4_OK);
        std::string v(static_cast<size_t>(needed), '\0');
        REQUIRE(ag4_get_field_value(f, id, i, v.data(), needed, &needed, nullptr) == AG4_OK);
        v.resize(static_cast<size_t>(needed) - 1);
        out.push_back(v);
    }
    return out;
}

void open_memory(Handle& h, MemoryStream& s) {
    const ag4_io io = memory_io(s, "mp3");
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.io = &io;
    REQUIRE(ag4_open(nullptr, &o, &h.file, nullptr) == AG4_OK);
}

#ifdef _WIN32
// The C++ exceptions this thread throws while an object of the class lives, the caught ones too.
thread_local int g_thrown = 0;
LONG CALLBACK count_thrown(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode == 0xE06D7363) ++g_thrown;   // the code of a C++ exception of MSVC
    return EXCEPTION_CONTINUE_SEARCH;
}
class ThrowCount {
public:
    ThrowCount() : handler_(AddVectoredExceptionHandler(1, count_thrown)) { g_thrown = 0; }
    ~ThrowCount() { RemoveVectoredExceptionHandler(handler_); }
    ThrowCount(const ThrowCount&) = delete;
    ThrowCount& operator=(const ThrowCount&) = delete;
    int count() const noexcept { return g_thrown; }

private:
    void* handler_;
};
#endif

}  // namespace

TEST_CASE("ag4_get_field: the fixtures") {
    Handle v24;
    REQUIRE(ag4_open(fixture_path("id3v24_comm.mp3").c_str(), nullptr, &v24.file, nullptr) == AG4_OK);
    CHECK(field(v24.file, AG4_FIELD_TITLE) == "Testtitel");
    CHECK(field(v24.file, AG4_FIELD_ARTIST) == "Testkuenstler");
    CHECK(field(v24.file, AG4_FIELD_ALBUM) == "Testalbum");
    CHECK(field(v24.file, AG4_FIELD_YEAR) == "2024");
    CHECK(field(v24.file, AG4_FIELD_DATE) == "2024-05-01");
    CHECK(field(v24.file, AG4_FIELD_TRACK) == "3");
    CHECK(field(v24.file, AG4_FIELD_GENRE) == "Rock");
    CHECK(field(v24.file, AG4_FIELD_COMMENT) == "Kommentar");
    CHECK(field(v24.file, AG4_FIELD_COMPOSER) == "Komponist");
    CHECK(field(v24.file, AG4_FIELD_LYRICS) == "<" + std::to_string(AG4_NOT_FOUND) + ">");
    Handle v1;
    REQUIRE(ag4_open(fixture_path("id3v1_only.mp3").c_str(), nullptr, &v1.file, nullptr) == AG4_OK);
    CHECK(field(v1.file, AG4_FIELD_TITLE) == "Testtitel");
    CHECK(field(v1.file, AG4_FIELD_COMMENT) == "Kommentar");
    CHECK(field(v1.file, AG4_FIELD_GENRE) == "Rock");
    Handle none;
    REQUIRE(ag4_open(fixture_path("no_tags_cbr.mp3").c_str(), nullptr, &none.file, nullptr) == AG4_OK);
    int32_t count = -1;
    CHECK(ag4_get_field_count(none.file, AG4_FIELD_TITLE, &count, nullptr) == AG4_OK);
    CHECK(count == 0);
}

TEST_CASE("ag4_get_field: several values, the priority of the tags, text that is not ASCII") {
    // ID3v2.4 with TPE1 "A" NUL "B" and a UTF-8 title "Grüße"; an ID3v1 tag with a title, an album and a genre behind the audio
    mb::Bytes frames = ib::frame("TPE1", ib::b({3, 'A', 0, 'B'}));
    ib::put(frames, ib::frame("TIT2", ib::b({3, 'G', 'r', 0xC3, 0xBC, 0xC3, 0x9F, 'e'})));
    mb::Bytes v1(128, std::byte{0});
    const std::string head = "TAGOld title";
    for (size_t i = 0; i < head.size(); ++i) v1[i] = static_cast<std::byte>(head[i]);
    const std::string album = "Old album";
    for (size_t i = 0; i < album.size(); ++i) v1[63 + i] = static_cast<std::byte>(album[i]);
    v1[127] = std::byte{17};
    MemoryStream s;
    s.data = mb::cat({ib::tag_bytes(4, 0, frames), mb::cbr(40, mb::FrameSpec{}), v1});
    Handle h;
    open_memory(h, s);
    CHECK(field(h.file, AG4_FIELD_ARTIST) == "A");
    CHECK(values(h.file, AG4_FIELD_ARTIST) == std::vector<std::string>{"A", "B"});
    CHECK(field(h.file, AG4_FIELD_TITLE) == "Gr\xC3\xBC\xC3\x9F" "e");   // from ID3v2, not the old ID3v1 title
    CHECK(field(h.file, AG4_FIELD_ALBUM) == "Old album");                  // only ID3v1 has it
    CHECK(values(h.file, AG4_FIELD_GENRE) == std::vector<std::string>{"Rock"});
}

TEST_CASE("ag4_get_field: the arguments and the size-query protocol") {
    Handle h;
    REQUIRE(ag4_open(fixture_path("id3v24_comm.mp3").c_str(), nullptr, &h.file, nullptr) == AG4_OK);
    for (int32_t bad : std::vector<int32_t>{AG4_FIELD_NONE, AG4_FIELD_REPLAYGAIN_ALBUM + 1, -1}) {
        INFO(bad);
        int32_t needed = 0, count = 0;
        CHECK(ag4_get_field(h.file, bad, nullptr, 0, &needed, nullptr) == AG4_INVALID_ARGUMENT);
        CHECK(ag4_get_field_count(h.file, bad, &count, nullptr) == AG4_INVALID_ARGUMENT);
        CHECK(ag4_get_field_value(h.file, bad, 0, nullptr, 0, &needed, nullptr) == AG4_INVALID_ARGUMENT);
    }
    CHECK(values(h.file, AG4_FIELD_REPLAYGAIN_ALBUM).empty());   // the last field is valid
    int32_t needed = 0;
    std::string small(9, 'x');   // "Testtitel" needs 10 bytes
    CHECK(ag4_get_field(h.file, AG4_FIELD_TITLE, small.data(), 9, &needed, nullptr) == AG4_BUFFER_TOO_SMALL);
    CHECK(needed == 10);
    CHECK(small == std::string(9, 'x'));
    CHECK(ag4_get_field_value(h.file, AG4_FIELD_TITLE, 1, nullptr, 0, &needed, nullptr) == AG4_NOT_FOUND);
    CHECK(ag4_get_field_value(h.file, AG4_FIELD_TITLE, -1, nullptr, 0, &needed, nullptr) == AG4_NOT_FOUND);
    CHECK(ag4_get_field(nullptr, AG4_FIELD_TITLE, nullptr, 0, &needed, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_get_field_count(h.file, AG4_FIELD_TITLE, nullptr, nullptr) == AG4_INVALID_ARGUMENT);
}

TEST_CASE("the getters: a value that is not there is an answer, not an exception") {
    // Most files lack some of the fields an application asks for; an exception per missing field was a tenth of the time of a scan.
    Handle h;
    REQUIRE(ag4_open(fixture_path("id3v24_comm.mp3").c_str(), nullptr, &h.file, nullptr) == AG4_OK);
    const ag4_file* f = h.file;
    int64_t tag = 0;
    REQUIRE(ag4_get_field_tag(f, AG4_FIELD_TITLE, &tag, nullptr) == AG4_OK);
    int64_t items[64];
    int32_t count = 0;
    REQUIRE(ag4_list_items(f, tag, items, 64, &count, nullptr) >= 0);
    REQUIRE(count > 0);
    const int64_t item = items[0];
    Handle changed;
    REQUIRE(ag4_open(fixture_path("id3v24_comm.mp3").c_str(), nullptr, &changed.file, nullptr) == AG4_OK);
    REQUIRE(ag4_remove_field(changed.file, AG4_FIELD_TITLE, nullptr) == AG4_OK);

    char buf[8] = "before";
    int32_t needed = 77;
    int64_t id = 77;
    const struct {
        const char* name;
        std::string message;
        std::function<ag4_status(ag4_error**)> call;
    } calls[] = {
        {"field", "the file has no value for this field", [&](ag4_error** e) { return ag4_get_field(f, AG4_FIELD_LYRICS, buf, sizeof buf, &needed, e); }},
        {"field value", "the field has 1 values, not one at index 1", [&](ag4_error** e) { return ag4_get_field_value(f, AG4_FIELD_TITLE, 1, buf, sizeof buf, &needed, e); }},
        {"field tag", "the file has no value for this field", [&](ag4_error** e) { return ag4_get_field_tag(f, AG4_FIELD_LYRICS, &id, e); }},
        {"tag field", "the tag has no value for this field", [&](ag4_error** e) { return ag4_get_tag_field(f, tag, AG4_FIELD_LYRICS, buf, sizeof buf, &needed, e); }},
        {"tag field value", "the field has 0 values, not one at index 0", [&](ag4_error** e) { return ag4_get_tag_field_value(f, tag, AG4_FIELD_LYRICS, 0, buf, sizeof buf, &needed, e); }},
        {"named field", "the file has no value for this field", [&](ag4_error** e) { return ag4_get_named_field(f, "MOOD", buf, sizeof buf, &needed, e); }},
        {"named field value", "the field has 0 values, not one at index 0", [&](ag4_error** e) { return ag4_get_named_field_value(f, "MOOD", 0, buf, sizeof buf, &needed, e); }},
        {"edited field", "the file has no value for this field", [&](ag4_error** e) { return ag4_get_edited_field(f, AG4_FIELD_LYRICS, buf, sizeof buf, &needed, e); }},
        {"edited field, removed", "the field was removed", [&](ag4_error** e) { return ag4_get_edited_field(changed.file, AG4_FIELD_TITLE, buf, sizeof buf, &needed, e); }},
        {"edited named field", "the file has no value for this field", [&](ag4_error** e) { return ag4_get_edited_named_field(f, "MOOD", buf, sizeof buf, &needed, e); }},
        {"item text", "the item has 1 texts", [&](ag4_error** e) { return ag4_get_item_text(f, item, 1, buf, sizeof buf, &needed, e); }},
        {"item number", "the item has 0 numbers", [&](ag4_error** e) { return ag4_get_item_number(f, item, 0, &id, e); }},
    };
    for (const auto& c : calls) {
        INFO(c.name);
        {
#ifdef _WIN32
            const ThrowCount thrown;
#endif
            CHECK(c.call(nullptr) == AG4_NOT_FOUND);
#ifdef _WIN32
            CHECK(thrown.count() == 0);
#endif
        }
        ag4_error* err = nullptr;
        CHECK(c.call(&err) == AG4_NOT_FOUND);
        REQUIRE(err != nullptr);
        char message[200] = "";
        int32_t length = 0;
        CHECK(ag4_error_message(err, message, sizeof message, &length) == AG4_OK);
        CHECK(std::string(message) == c.message);
        ag4_error_free(err);
        CHECK(std::string(buf) == "before");   // nothing is written
        CHECK(needed == 77);
        CHECK(id == 77);
    }
#ifdef _WIN32
    const ThrowCount thrown;   // the count works: a wrong argument still throws inside
    CHECK(ag4_get_field(nullptr, AG4_FIELD_TITLE, nullptr, 0, nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(thrown.count() == 1);
#endif
}
