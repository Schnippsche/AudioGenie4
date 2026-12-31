// SPDX-License-Identifier: LGPL-2.1-or-later
// M3 Task 1: the EditSet, the replaceable model of the handle, and the write map of the fields (the inverse of the read map).
#include "catch2/catch_amalgamated.hpp"

#include "core/enums.hpp"
#include "model/model.hpp"
#include "session/edit_set.hpp"
#include "session/file.hpp"
#include "session/ids.hpp"
#include "support/id3v2_builder.hpp"
#include "support/memory_io.hpp"
#include "support/mpeg_builder.hpp"
#include "tags/fields.hpp"
#include "tags/fields_write.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <cstdlib>
#include <new>
#include <string>
#include <vector>

using namespace testsupport;
namespace mb = testsupport::mpegb;
namespace ib = id3v2_builder;
using ag4::EditSet;
using ag4::Field;

// A failing allocation on demand: the replacement of the global operator new[] (this executable only; array new is used by the image slots of
// the handle and little else) throws bad_alloc once, when the flag is set.  The flag is cleared by the throw.
namespace {
thread_local bool g_fail_next_array_new = false;
}
void* operator new[](std::size_t n) {
    if (g_fail_next_array_new) {
        g_fail_next_array_new = false;
        throw std::bad_alloc();
    }
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {

// ---- EditSet

TEST_CASE("EditSet: a new set is empty") {
    EditSet e;
    CHECK(e.empty());
    CHECK(e.edits().empty());
    CHECK(e.find(Field::Title) == nullptr);
}

TEST_CASE("EditSet: setting a field twice keeps the later value and the position of the first edit") {
    EditSet e;
    e.set(Field::Title, "first");
    e.set(Field::Artist, "artist");
    e.set(Field::Title, "second");
    REQUIRE(e.edits().size() == 2);
    CHECK(e.edits()[0].field == Field::Title);
    REQUIRE(e.edits()[0].value.has_value());
    CHECK(*e.edits()[0].value == "second");
    CHECK(e.edits()[1].field == Field::Artist);
    CHECK(*e.edits()[1].value == "artist");
    CHECK_FALSE(e.empty());
}

TEST_CASE("EditSet: remove after set gives a removal, set after remove gives a value, both in place") {
    EditSet e;
    e.set(Field::Album, "a");
    e.set(Field::Genre, "g");
    e.remove(Field::Album);
    REQUIRE(e.edits().size() == 2);
    CHECK(e.edits()[0].field == Field::Album);
    CHECK_FALSE(e.edits()[0].value.has_value());
    e.set(Field::Album, "again");
    REQUIRE(e.edits().size() == 2);
    CHECK(*e.edits()[0].value == "again");
    // a removal of a field never edited is an edit too
    e.remove(Field::Year);
    REQUIRE(e.edits().size() == 3);
    CHECK(e.edits()[2].field == Field::Year);
    CHECK_FALSE(e.edits()[2].value.has_value());
}

TEST_CASE("EditSet: find returns the edit of a field, an empty value is a value, not a removal") {
    EditSet e;
    e.set(Field::Comment, "");
    e.remove(Field::Lyrics);
    const ag4::FieldEdit* c = e.find(Field::Comment);
    REQUIRE(c != nullptr);
    REQUIRE(c->value.has_value());
    CHECK(c->value->empty());
    const ag4::FieldEdit* l = e.find(Field::Lyrics);
    REQUIRE(l != nullptr);
    CHECK_FALSE(l->value.has_value());
    CHECK(e.find(Field::Bpm) == nullptr);
}

TEST_CASE("EditSet: clear empties the set and the next edit starts a new order") {
    EditSet e;
    e.set(Field::Title, "t");
    e.set(Field::Artist, "a");
    e.clear();
    CHECK(e.empty());
    CHECK(e.find(Field::Title) == nullptr);
    e.set(Field::Artist, "x");
    e.set(Field::Title, "y");
    REQUIRE(e.edits().size() == 2);
    CHECK(e.edits()[0].field == Field::Artist);
}

// ---- the replaceable model of the handle

struct Handle {
    ag4_file* file = nullptr;
    ~Handle() { ag4_close(file); }
};

struct Opened {
    MemoryStream stream;
    ag4_io io{};
    Handle h;
    explicit Opened(mb::Bytes data) {
        stream.data = std::move(data);
        io = memory_io(stream, "mp3");
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.io = &io;
        REQUIRE(ag4_open(nullptr, &o, &h.file, nullptr) == AG4_OK);
    }
};

mb::Bytes apic_frame(int type) {
    // text encoding 0, MIME "image/png", NUL, picture type, empty description, NUL, a few data bytes
    mb::Bytes d = ib::b({0});
    ib::put(d, ib::text("image/png"));
    ib::put(d, ib::b({0, type, 0, 1, 2, 3, 4}));
    return ib::frame("APIC", d);
}

mb::Bytes file_with(const std::string& title, int pictures) {
    mb::Bytes frames = ib::frame("TIT2", [&] {
        mb::Bytes t = ib::b({3});
        ib::put(t, ib::text(title));
        return t;
    }());
    for (int i = 0; i < pictures; ++i) ib::put(frames, apic_frame(3));
    return mb::cat({ib::tag_bytes(4, 0, frames), mb::cbr(40, mb::FrameSpec{})});
}

TEST_CASE("install_written_state: replaces model and identity, resets the lazy members, sizes image_infos, clears the edits") {
    Opened a(file_with("old", 0));
    Opened b(file_with("new title", 2));
    ag4_file& fa = *a.h.file;
    REQUIRE(fa.model.pictures.size() == 0);
    REQUIRE(b.h.file->model.pictures.size() == 2);
    ag4::Identity next_identity = b.h.file->identity;
    next_identity.sample ^= 0x5A5A;   // distinguishable from the old one

    // make the lazy members hold values
    (void)fa.id_index.get([&] { return ag4::build_id_index(fa.model); });
    (void)fa.exact_ranges.get([&] { return ag4::AudioRanges{}; });
    REQUIRE(fa.id_index.peek() != nullptr);
    REQUIRE(fa.exact_ranges.peek() != nullptr);
    fa.tag_edits.set_field(Field::Title, "pending");
    const ag4::Identity old_identity = fa.identity;

    ag4::with_exclusive(fa, [&](ag4_file& f, ag4::HandleState::Exclusive&) {
        ag4::install_written_state(f, next_identity, b.h.file->model);
    });

    CHECK(fa.identity.sample == next_identity.sample);
    CHECK(fa.identity.sample != old_identity.sample);
    CHECK(fa.model.pictures.size() == 2);
    CHECK(fa.model.tags.size() == b.h.file->model.tags.size());
    CHECK(ag4::field_values(fa.model, Field::Title) == std::vector<std::string>{"new title"});
    CHECK(fa.id_index.peek() == nullptr);
    CHECK(fa.exact_ranges.peek() == nullptr);
    CHECK(fa.tag_edits.empty());
    REQUIRE(fa.image_infos != nullptr);
    // one lazy slot per picture of the new model (a third would be outside; the two exist and are empty)
    CHECK(fa.image_infos[0].peek() == nullptr);
    CHECK(fa.image_infos[1].peek() == nullptr);
    (void)fa.image_infos[1].get([] { return ag4::ImageInfo{}; });
    CHECK(fa.image_infos[1].peek() != nullptr);
    CHECK(fa.image_infos[0].peek() == nullptr);
    // the lookups work on the new model
    (void)fa.id_index.get([&] { return ag4::build_id_index(fa.model); });
    CHECK(fa.id_index.peek() != nullptr);
}

TEST_CASE("install_written_state: if the allocation fails nothing changes (identity, model, image slots, lazy values, edits)") {
    Opened a(file_with("old", 1));
    Opened b(file_with("new title", 3));
    ag4_file& fa = *a.h.file;
    (void)fa.id_index.get([&] { return ag4::build_id_index(fa.model); });
    (void)fa.exact_ranges.get([&] { return ag4::AudioRanges{}; });
    const ag4::ImageInfo& slot = fa.image_infos[0].get([] { return ag4::ImageInfo{}; });
    fa.tag_edits.set_field(Field::Title, "pending");
    const auto sample = fa.identity.sample;
    const auto* old_slots = fa.image_infos.get();
    ag4::Identity next = b.h.file->identity;
    next.sample ^= 0x5A5A;

    g_fail_next_array_new = true;
    bool threw = false;
    try {
        ag4::with_exclusive(fa, [&](ag4_file& f, ag4::HandleState::Exclusive&) { ag4::install_written_state(f, next, b.h.file->model); });
    } catch (const std::bad_alloc&) {
        threw = true;
    }
    g_fail_next_array_new = false;
    REQUIRE(threw);

    CHECK(fa.identity.sample == sample);
    CHECK(fa.model.pictures.size() == 1);
    CHECK(ag4::field_values(fa.model, Field::Title) == std::vector<std::string>{"old"});
    CHECK(fa.image_infos.get() == old_slots);
    CHECK(fa.image_infos[0].peek() == &slot);   // the old slot still holds its value
    CHECK(fa.id_index.peek() != nullptr);
    CHECK(fa.exact_ranges.peek() != nullptr);
    REQUIRE(fa.tag_edits.segments().size() == 1);
    CHECK(*fa.tag_edits.segments().front().edits.find(Field::Title)->value == "pending");
}

TEST_CASE("install_written_state: a model with fewer pictures replaces the old one") {
    Opened a(file_with("t", 2));
    Opened b(file_with("u", 0));
    (void)a.h.file->image_infos[0].get([] { return ag4::ImageInfo{}; });
    ag4::with_exclusive(*a.h.file, [&](ag4_file& f, ag4::HandleState::Exclusive&) {
        ag4::install_written_state(f, b.h.file->identity, b.h.file->model);
    });
    CHECK(a.h.file->model.pictures.empty());
    CHECK(ag4::field_values(a.h.file->model, Field::Title) == std::vector<std::string>{"u"});
}

TEST_CASE("install_written_state: two handles of one thread stay independent") {
    Opened a(file_with("alpha", 0));
    Opened b(file_with("beta", 1));
    Opened src(file_with("written", 1));
    a.h.file->tag_edits.set_field(Field::Title, "edit a");
    b.h.file->tag_edits.set_field(Field::Title, "edit b");
    ag4::with_exclusive(*a.h.file, [&](ag4_file& f, ag4::HandleState::Exclusive&) {
        ag4::install_written_state(f, src.h.file->identity, src.h.file->model);
    });
    CHECK(a.h.file->tag_edits.empty());
    REQUIRE(b.h.file->tag_edits.segments().size() == 1);
    CHECK(*b.h.file->tag_edits.segments().front().edits.find(Field::Title)->value == "edit b");
    CHECK(ag4::field_values(b.h.file->model, Field::Title) == std::vector<std::string>{"beta"});
    CHECK(b.h.file->model.pictures.size() == 1);
    CHECK(ag4::field_values(a.h.file->model, Field::Title) == std::vector<std::string>{"written"});
}

TEST_CASE("handle: a new handle starts without edits") {
    Opened a(file_with("x", 0));
    CHECK(a.h.file->tag_edits.empty());
}

// ---- the field map

// A tag of the given kind with one item `key` (with the description a TXXX needs), as the reader would build it.
std::vector<std::string> read_back(ag4::TagType type, const std::string& key, Field field) {
    ag4::TagInstance tag;
    tag.type = type;
    ag4::Item item;
    item.key = key;
    item.kind = ag4::ItemKind::Text;
    item.texts = {"3/12"};
    if (key == "TXXX") item.description = ag4::id3v2_field_description(field);
    tag.items.push_back(item);
    return ag4::field_values(tag, field);
}

constexpr Field kAll[] = {Field::Title, Field::Artist, Field::Album, Field::AlbumArtist, Field::Composer, Field::Genre, Field::Year, Field::Date,
                          Field::Track, Field::TrackTotal, Field::Disc, Field::DiscTotal, Field::Comment, Field::Lyrics, Field::Copyright,
                          Field::Encoder, Field::Bpm, Field::Isrc, Field::Compilation, Field::Rating, Field::ReplayGainTrack,
                          Field::ReplayGainAlbum};

TEST_CASE("id3v2_frame_ids: the values of the plan, both versions") {
    using V = std::vector<std::string>;
    CHECK(ag4::id3v2_frame_ids(Field::Title, 3) == V{"TIT2"});
    CHECK(ag4::id3v2_frame_ids(Field::Artist, 3) == V{"TPE1"});
    CHECK(ag4::id3v2_frame_ids(Field::Album, 4) == V{"TALB"});
    CHECK(ag4::id3v2_frame_ids(Field::AlbumArtist, 3) == V{"TPE2"});
    CHECK(ag4::id3v2_frame_ids(Field::Composer, 4) == V{"TCOM"});
    CHECK(ag4::id3v2_frame_ids(Field::Genre, 3) == V{"TCON"});
    CHECK(ag4::id3v2_frame_ids(Field::Year, 3) == V{"TYER"});
    CHECK(ag4::id3v2_frame_ids(Field::Date, 3) == V{"TYER"});
    CHECK(ag4::id3v2_frame_ids(Field::Year, 4) == V{"TDRC"});
    CHECK(ag4::id3v2_frame_ids(Field::Date, 4) == V{"TDRC"});
    CHECK(ag4::id3v2_frame_ids(Field::Track, 3) == V{"TRCK"});
    CHECK(ag4::id3v2_frame_ids(Field::TrackTotal, 4) == V{"TRCK"});
    CHECK(ag4::id3v2_frame_ids(Field::Disc, 3) == V{"TPOS"});
    CHECK(ag4::id3v2_frame_ids(Field::DiscTotal, 4) == V{"TPOS"});
    CHECK(ag4::id3v2_frame_ids(Field::Comment, 3) == V{"COMM"});
    CHECK(ag4::id3v2_frame_ids(Field::Lyrics, 4) == V{"USLT"});
    CHECK(ag4::id3v2_frame_ids(Field::Copyright, 3) == V{"TCOP"});
    CHECK(ag4::id3v2_frame_ids(Field::Encoder, 4) == V{"TSSE"});
    CHECK(ag4::id3v2_frame_ids(Field::Bpm, 3) == V{"TBPM"});
    CHECK(ag4::id3v2_frame_ids(Field::Isrc, 4) == V{"TSRC"});
    CHECK(ag4::id3v2_frame_ids(Field::Compilation, 3) == V{"TCMP"});
    CHECK(ag4::id3v2_frame_ids(Field::Rating, 4) == V{"POPM"});
    CHECK(ag4::id3v2_frame_ids(Field::ReplayGainTrack, 3) == V{"TXXX"});
    CHECK(ag4::id3v2_frame_ids(Field::ReplayGainAlbum, 4) == V{"TXXX"});
    CHECK(ag4::id3v2_field_description(Field::ReplayGainTrack) == "REPLAYGAIN_TRACK_GAIN");
    CHECK(ag4::id3v2_field_description(Field::ReplayGainAlbum) == "REPLAYGAIN_ALBUM_GAIN");
    CHECK(ag4::id3v2_field_description(Field::Rating).empty());
}

TEST_CASE("id3v2_frame_ids: None and other versions give nothing") {
    for (uint8_t v : {uint8_t{3}, uint8_t{4}}) CHECK(ag4::id3v2_frame_ids(Field::None, v).empty());
    for (uint8_t v : {uint8_t{0}, uint8_t{1}, uint8_t{2}, uint8_t{5}, uint8_t{255}}) CHECK(ag4::id3v2_frame_ids(Field::Title, v).empty());
}

TEST_CASE("id3v2_frame_ids: every frame it names is read back by the read map as that field") {
    for (uint8_t version : {uint8_t{3}, uint8_t{4}}) {
        for (Field f : kAll) {
            for (const std::string& id : ag4::id3v2_frame_ids(f, version)) {
                INFO("field " << static_cast<int>(f) << " frame " << id << " v2." << int(version));
                CHECK_FALSE(read_back(version == 4 ? ag4::TagType::Id3v2_4 : ag4::TagType::Id3v2_3, id, f).empty());
            }
        }
    }
}

TEST_CASE("id3v2_frame_ids: every frame the read map takes for a field is written, or is a known read-only alias") {
    // frames the read map accepts besides the written one (the reader is lenient, the writer is not)
    const auto alias = [](Field f, const std::string& id) {
        if (f == Field::Encoder && id == "TENC") return true;                                   // TSSE is written, TENC is the encoded-by frame
        if ((f == Field::Year || f == Field::Date) && (id == "TYER" || id == "TDRC")) return true;   // the other version's date frame
        return false;
    };
    const std::vector<std::string> candidates = {"TIT2", "TPE1", "TALB", "TPE2", "TCOM", "TCON", "TYER", "TDRC", "TRCK", "TPOS", "COMM", "USLT",
                                                  "TCOP", "TSSE", "TENC", "TBPM", "TSRC", "TCMP", "POPM", "TXXX"};
    for (Field f : kAll) {
        for (uint8_t version : {uint8_t{3}, uint8_t{4}}) {
            const std::vector<std::string> written = ag4::id3v2_frame_ids(f, version);
            CHECK_FALSE(written.empty());
            for (const std::string& id : candidates) {
                if (read_back(version == 4 ? ag4::TagType::Id3v2_4 : ag4::TagType::Id3v2_3, id, f).empty()) continue;
                INFO("field " << static_cast<int>(f) << " is read from " << id << " in v2." << int(version));
                CHECK((std::find(written.begin(), written.end(), id) != written.end() || alias(f, id)));
            }
        }
    }
}

TEST_CASE("id3v1_field: the keys of the ID3v1 reader") {
    using O = std::optional<std::string>;
    CHECK(ag4::id3v1_field(Field::Title) == O{"TITLE"});
    CHECK(ag4::id3v1_field(Field::Artist) == O{"ARTIST"});
    CHECK(ag4::id3v1_field(Field::Album) == O{"ALBUM"});
    CHECK(ag4::id3v1_field(Field::Year) == O{"YEAR"});
    CHECK(ag4::id3v1_field(Field::Date) == O{"YEAR"});
    CHECK(ag4::id3v1_field(Field::Comment) == O{"COMMENT"});
    CHECK(ag4::id3v1_field(Field::Track) == O{"TRACK"});
    CHECK(ag4::id3v1_field(Field::Genre) == O{"GENRE"});
    for (Field f : {Field::None, Field::AlbumArtist, Field::Composer, Field::TrackTotal, Field::Disc, Field::DiscTotal, Field::Lyrics,
                    Field::Copyright, Field::Encoder, Field::Bpm, Field::Isrc, Field::Compilation, Field::Rating, Field::ReplayGainTrack,
                    Field::ReplayGainAlbum})
        CHECK_FALSE(ag4::id3v1_field(f).has_value());
}

TEST_CASE("id3v1_field: every key the ID3v1 reader maps to a field is named by the write map") {
    for (Field f : kAll) {
        const std::optional<std::string> key = ag4::id3v1_field(f);
        for (const char* k : {"TITLE", "ARTIST", "ALBUM", "YEAR", "COMMENT", "TRACK", "GENRE"}) {
            if (read_back(ag4::TagType::Id3v1, k, f).empty()) continue;
            INFO("field " << static_cast<int>(f) << " is read from " << k);
            REQUIRE(key.has_value());
            CHECK(*key == k);
        }
        if (key) CHECK_FALSE(read_back(ag4::TagType::Id3v1, *key, f).empty());
    }
}

}  // namespace
