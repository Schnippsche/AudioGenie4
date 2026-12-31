// SPDX-License-Identifier: LGPL-2.1-or-later
// What the audit of all tags against their specifications changed (2026-12-26, docs/formats/tag-spec-audit.md), B3 to B10, through the C API: a value is read,
// changed and read again from the saved file, and the bytes on the disk are looked at where the format fixes them.
#include "catch2/catch_amalgamated.hpp"

#include "support/asf_builder.hpp"
#include "support/id3v2_builder.hpp"
#include "support/mp4_builder.hpp"
#include "support/ogg_builder.hpp"
#include "support/tag_save.hpp"
#include "support/write_checks.hpp"
#include "tags/fields.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace mb = testsupport::mp4b;
namespace ab = testsupport::asfb;
namespace ob = testsupport::oggb;
namespace ib = id3v2_builder;
using namespace tagsave;

bool good(ag4_status st) { return st == AG4_OK || st == AG4_OK_WITH_WARNINGS; }
bool holds(const Bytes& b, const Bytes& part) { return std::search(b.begin(), b.end(), part.begin(), part.end()) != b.end(); }
ag4_status set(const Handle& h, int64_t tag, int32_t field, const char* value) { return ag4_set_tag_field(h.file, tag, field, value, nullptr); }
void change(const Handle& h, int64_t tag, int32_t field, const char* value) {
    REQUIRE((value ? set(h, tag, field, value) : ag4_remove_tag_field(h.file, tag, field, nullptr)) == AG4_OK);
    REQUIRE(good(save(h)));
}
const ag4::TagInstance& tag(const Handle& h, ag4::TagType type) {
    for (const ag4::TagInstance& t : h.file->model.tags)
        if (t.type == type) return t;
    throw std::runtime_error("no such tag");
}
int64_t id(const ag4::TagInstance& t) { return static_cast<int64_t>(t.id); }
// "key=text|text" of every item.
std::vector<std::string> items(const ag4::TagInstance& t) {
    std::vector<std::string> out;
    for (const ag4::Item& i : t.items) {
        std::string s = i.key + "=";
        for (size_t k = 0; k < i.texts.size(); ++k) s += (k ? "|" : "") + i.texts[k];
        out.push_back(s);
    }
    return out;
}

// ---- MP4

Bytes mp4_with(const mb::Part& in_udta) {
    mb::MovieSpec m;
    const mb::tracks::Aac sound;   // a name: gcc 13 warns about the temporary
    m.tracks = {mb::tracks::aac(sound)};
    m.moov_extra = mb::udta({in_udta});
    return mb::file_of(m).bytes;
}
Bytes with_items(const std::vector<mb::Part>& list) { return mp4_with(mb::itunes_meta(list)); }
mb::Part plain(const std::string& key, const Bytes& value) { return mb::ilst_item(key, {mb::data_atom(0, value)}); }

// ---- ASF

Bytes asf_with(const std::vector<ab::Attr>& extended) {
    ab::FileSpec s;
    s.title = "T";
    s.extended = extended;
    return ab::build(s).bytes;
}

// ---- Ogg

Bytes opus_with(const std::vector<ob::Field>& fields, ob::Codec codec = ob::Codec::Opus) {
    ob::StreamSpec s;
    s.codec = codec;
    s.comment.fields = fields;
    ob::FileSpec f;
    f.links = {{s}};
    return ob::build_file(f).bytes;
}

// ---- ID3v2

Bytes id3_with(int version, const std::vector<std::pair<std::string, Bytes>>& frames) {
    Bytes body;
    for (const auto& [key, data] : frames) ib::put(body, version == 2 ? ib::frame22(key, data) : ib::frame(key, data, 0, version));
    return cat(ib::tag_bytes(version, 0, body, 200), writecheck::audio_10000());
}
Bytes latin1(const std::string& s) { return cat(ib::b({0}), ib::text(s)); }

}  // namespace

TEST_CASE("audit B3: the integer items of an ilst are numbers without a type too, and trkn has 6 or 8 bytes", "[spec-audit][mp4]") {
    const TagFile f(with_items({plain("tmpo", mb::bytes_of({0, 128})), plain("cpil", mb::bytes_of({1})), plain("stik", mb::bytes_of({2})), plain("rtng", mb::bytes_of({4})),
                                plain("tves", mb::bytes_of({0, 0, 1, 2})), plain("trkn", mb::bytes_of({0, 0, 0, 5, 0, 12})), plain("abcd", mb::bytes_of({1}))}),
                    "song.m4a");
    const ag4::TagInstance& t = tag(f.h, ag4::TagType::Mp4Ilst);
    CHECK(items(t) == std::vector<std::string>{"tmpo=128", "cpil=1", "stik=2", "rtng=4", "tves=258", "trkn=5/12", "abcd="});
    CHECK(tag_field(f.h, id(t), AG4_FIELD_BPM) == "128");
    CHECK(tag_field(f.h, id(t), AG4_FIELD_COMPILATION) == "1");
    CHECK(tag_field(f.h, id(t), AG4_FIELD_TRACK) == "5");
    CHECK(tag_field(f.h, id(t), AG4_FIELD_TRACK_TOTAL) == "12");
    REQUIRE(set(f.h, id(t), AG4_FIELD_BPM, "90") == AG4_OK);
    change(f.h, id(t), AG4_FIELD_TRACK, "6");
    const ag4::TagInstance& now = tag(f.h, ag4::TagType::Mp4Ilst);
    CHECK(items(now) == std::vector<std::string>{"tmpo=90", "cpil=1", "stik=2", "rtng=4", "tves=258", "trkn=6/12", "abcd="});
}

TEST_CASE("audit B4: the names of freeform items are read in any case, and changed under the name that is there", "[spec-audit][mp4]") {
    const std::string mean = "com.apple.iTunes";
    const TagFile f(with_items({mb::freeform_text(mean, "REPLAYGAIN_TRACK_GAIN", "-6.50 dB"), mb::freeform_text(mean, "Replaygain_Album_Gain", "-7.00 dB"), mb::freeform_text(mean, "isrc", "DEA123456789"),
                                mb::freeform_text(mean, "ISRC", "second")}),
                    "song.m4a");
    const auto now = [&]() -> const ag4::TagInstance& { return tag(f.h, ag4::TagType::Mp4Ilst); };
    CHECK(tag_field(f.h, id(now()), AG4_FIELD_REPLAYGAIN_TRACK) == "-6.50 dB");
    CHECK(tag_field(f.h, id(now()), AG4_FIELD_REPLAYGAIN_ALBUM) == "-7.00 dB");
    CHECK(tag_field(f.h, id(now()), AG4_FIELD_ISRC) == "DEA123456789");
    REQUIRE(set(f.h, id(now()), AG4_FIELD_REPLAYGAIN_TRACK, "-1.00 dB") == AG4_OK);
    change(f.h, id(now()), AG4_FIELD_ISRC, "DEA000000001");
    const std::string head = "----:" + mean + ":";
    CHECK(items(now()) == std::vector<std::string>{head + "REPLAYGAIN_TRACK_GAIN=-1.00 dB", head + "Replaygain_Album_Gain=-7.00 dB", head + "isrc=DEA000000001"});
    change(f.h, id(now()), AG4_FIELD_REPLAYGAIN_ALBUM, nullptr);
    CHECK(items(now()) == std::vector<std::string>{head + "REPLAYGAIN_TRACK_GAIN=-1.00 dB", head + "isrc=DEA000000001"});
}

TEST_CASE("audit B5: ASF files have a compilation flag and the ReplayGain", "[spec-audit][asf]") {
    const TagFile f(asf_with({ab::bool_attr("WM/IsCompilation", true), ab::string_attr("replaygain_track_gain", "-6.50 dB")}), "song.wma");
    const auto now = [&]() -> const ag4::TagInstance& { return tag(f.h, ag4::TagType::AsfExtended); };
    CHECK(tag_field(f.h, id(now()), AG4_FIELD_COMPILATION) == "1");
    CHECK(tag_field(f.h, id(now()), AG4_FIELD_REPLAYGAIN_TRACK) == "-6.50 dB");
    REQUIRE(set(f.h, id(now()), AG4_FIELD_COMPILATION, "0") == AG4_OK);
    CHECK(set(f.h, id(now()), AG4_FIELD_COMPILATION, "yes") == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(set(f.h, id(now()), AG4_FIELD_COMPILATION, "2") == AG4_VALUE_NOT_REPRESENTABLE);
    REQUIRE(set(f.h, id(now()), AG4_FIELD_REPLAYGAIN_ALBUM, "-3.00 dB") == AG4_OK);
    change(f.h, id(now()), AG4_FIELD_REPLAYGAIN_TRACK, "-1.00 dB");
    CHECK(items(now()) == std::vector<std::string>{"WM/IsCompilation=", "replaygain_track_gain=-1.00 dB", "REPLAYGAIN_ALBUM_GAIN=-3.00 dB"});
    CHECK(tag_field(f.h, id(now()), AG4_FIELD_COMPILATION) == "0");
    change(f.h, id(now()), AG4_FIELD_COMPILATION, nullptr);
    change(f.h, id(now()), AG4_FIELD_REPLAYGAIN_TRACK, nullptr);
    CHECK(items(now()) == std::vector<std::string>{"REPLAYGAIN_ALBUM_GAIN=-3.00 dB"});
    change(f.h, id(now()), AG4_FIELD_COMPILATION, "1");
    REQUIRE(now().items.size() == 2);
    CHECK(now().items[1].kind == ag4::ItemKind::Number);   // a new one is a BOOL
}

TEST_CASE("audit B6: the album box of 3GPP holds the track number", "[spec-audit][mp4]") {
    const TagFile f(mp4_with(mb::asset_albm("eng", "Album", 5)), "song.3gp");
    const auto now = [&]() -> const ag4::TagInstance& { return tag(f.h, ag4::TagType::Asset3gpp); };
    CHECK(tag_field(f.h, id(now()), AG4_FIELD_TRACK) == "5");
    CHECK(set(f.h, id(now()), AG4_FIELD_TRACK, "5/12") == AG4_VALUE_NOT_REPRESENTABLE);   // the box has no total
    CHECK(set(f.h, id(now()), AG4_FIELD_TRACK, "256") == AG4_VALUE_NOT_REPRESENTABLE);    // it has one byte
    CHECK(set(f.h, id(now()), AG4_FIELD_TRACK, "A") == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(set(f.h, id(now()), AG4_FIELD_TRACK_TOTAL, "12") == AG4_UNSUPPORTED);
    SECTION("the number changes, the title stays") {
        change(f.h, id(now()), AG4_FIELD_TRACK, "255");
        CHECK(items(now()) == std::vector<std::string>{"albm=Album|255"});
    }
    SECTION("the title changes, the number stays") {
        change(f.h, id(now()), AG4_FIELD_ALBUM, "Other");
        CHECK(items(now()) == std::vector<std::string>{"albm=Other|5"});
    }
    SECTION("the number goes, then the title") {
        change(f.h, id(now()), AG4_FIELD_TRACK, nullptr);
        CHECK(items(now()) == std::vector<std::string>{"albm=Album"});
    }
    SECTION("the title goes, the number stays; then the number goes, and the box with it") {
        REQUIRE(set(f.h, id(now()), AG4_FIELD_TITLE, "T") == AG4_OK);
        change(f.h, id(now()), AG4_FIELD_ALBUM, nullptr);
        CHECK(items(now()) == std::vector<std::string>{"albm=|5", "titl=T"});
        change(f.h, id(now()), AG4_FIELD_TRACK, nullptr);
        CHECK(items(now()) == std::vector<std::string>{"titl=T"});
    }
    SECTION("a number without an album box makes one") {
        const TagFile g(mp4_with(mb::asset_text("titl", "eng", "T")), "song.3gp");
        change(g.h, id(tag(g.h, ag4::TagType::Asset3gpp)), AG4_FIELD_TRACK, "7");
        CHECK(items(tag(g.h, ag4::TagType::Asset3gpp)) == std::vector<std::string>{"titl=T", "albm=|7"});
    }
}

TEST_CASE("audit B7: IPLS and the text frames of iTunes that begin with G and M are texts", "[spec-audit][id3v2]") {
    const Bytes people = cat(cat(ib::b({0}), ib::text("producer")), cat(ib::b({0}), cat(ib::text("Someone"), ib::b({0}))));
    SECTION("ID3v2.3") {
        const TagFile f(id3_with(3, {{"TIT2", latin1("T")}, {"IPLS", people}, {"GRP1", latin1("Group")}, {"MVNM", latin1("Allegro")}, {"MVIN", latin1("1/4")}}), "song.mp3");
        const auto now = [&]() -> const ag4::TagInstance& { return tag(f.h, ag4::TagType::Id3v2_3); };
        REQUIRE(items(now()).size() == 5);
        CHECK(items(now())[1].starts_with("IPLS=producer|Someone"));
        CHECK(items(now())[2] == "GRP1=Group");
        CHECK(items(now())[3] == "MVNM=Allegro");
        CHECK(items(now())[4] == "MVIN=1/4");
        for (const char* key : {"GRP1", "MVNM", "MVIN"}) REQUIRE(ag4_set_item_text(f.h.file, id(now()), key, nullptr, nullptr, "2/4", nullptr, nullptr) == AG4_OK);
        REQUIRE(good(save(f.h)));
        CHECK(items(now())[2] == "GRP1=2/4");
        CHECK(items(now())[3] == "MVNM=2/4");
        CHECK(items(now())[4] == "MVIN=2/4");
        CHECK(items(now()).size() == 5);
        CHECK(holds(f.contents(), people));   // not named: as it was
    }
    SECTION("ID3v2.2") {
        const TagFile f(id3_with(2, {{"IPL", people}, {"GP1", latin1("Group")}, {"MVN", latin1("Allegro")}, {"MVI", latin1("1/4")}}), "song.mp3");
        const std::vector<std::string> got = items(tag(f.h, ag4::TagType::Id3v2_2));
        REQUIRE(got.size() == 4);
        CHECK(got[0].starts_with("IPL=producer|Someone"));
        CHECK(got[1] == "GP1=Group");
        CHECK(got[2] == "MVN=Allegro");
        CHECK(got[3] == "MVI=1/4");
    }
}

TEST_CASE("audit B9: the genre references RX and CR of ID3v2.4 have no parentheses", "[spec-audit][id3v2]") {
    CHECK(ag4::resolve_genre("RX") == std::vector<std::string>{"Remix"});
    CHECK(ag4::resolve_genre("CR") == std::vector<std::string>{"Cover"});
    CHECK(ag4::resolve_genre("(RX)") == std::vector<std::string>{"Remix"});
    CHECK(ag4::resolve_genre("RXY") == std::vector<std::string>{"RXY"});
    CHECK(ag4::resolve_genre("cr") == std::vector<std::string>{"cr"});
}

TEST_CASE("audit B10: the gain of an Opus stream is R128_TRACK_GAIN (RFC 7845, 5.2.1), 5 dB below the ReplayGain", "[spec-audit][ogg]") {
    // -11.5 dB to -23 LUFS in Q7.8 is -2944; the ReplayGain refers to -18 LUFS: -6.5 dB
    const TagFile f(opus_with({{"TITLE", "T"}, {"R128_TRACK_GAIN", "-2944"}, {"REPLAYGAIN_TRACK_GAIN", "+9.99 dB"}, {"R128_ALBUM_GAIN", "0"}}), "song.opus");
    const auto now = [&]() -> const ag4::TagInstance& { return tag(f.h, ag4::TagType::VorbisComment); };
    const auto fields = [&] {
        std::vector<std::string> all = items(now());
        all.erase(all.begin());   // the vendor
        return all;
    };
    CHECK(tag_field(f.h, id(now()), AG4_FIELD_REPLAYGAIN_TRACK) == "-6.50 dB");
    CHECK(tag_field(f.h, id(now()), AG4_FIELD_REPLAYGAIN_ALBUM) == "5.00 dB");
    SECTION("a change writes the integer, and the name RFC 7845 does not want goes") {
        change(f.h, id(now()), AG4_FIELD_REPLAYGAIN_TRACK, "-6.37 dB");
        CHECK(fields() == std::vector<std::string>{"TITLE=T", "R128_TRACK_GAIN=-2911", "R128_ALBUM_GAIN=0"});
        CHECK(tag_field(f.h, id(now()), AG4_FIELD_REPLAYGAIN_TRACK) == "-6.37 dB");
    }
    SECTION("a removal takes both") {
        change(f.h, id(now()), AG4_FIELD_REPLAYGAIN_TRACK, nullptr);
        CHECK(fields() == std::vector<std::string>{"TITLE=T", "R128_ALBUM_GAIN=0"});
    }
    SECTION("what 16 bits of Q7.8 cannot hold, or is no number, is refused; every value with two decimals reads back as it was given") {
        for (const char* bad : {"loud", "200 dB", "-130 dB", "1. dB", "nan", "", "1e1 dB", "1,5 dB"}) {
            INFO(bad);
            const TagFile g(opus_with({{"TITLE", "T"}}), "song.opus");
            const int64_t t = id(tag(g.h, ag4::TagType::VorbisComment));
            const ag4_status call = set(g.h, t, AG4_FIELD_REPLAYGAIN_TRACK, bad);
            CHECK((call == AG4_VALUE_NOT_REPRESENTABLE || (call == AG4_OK && save(g.h) == AG4_VALUE_NOT_REPRESENTABLE)));
        }
        for (const auto& [given, read] : std::vector<std::pair<const char*, const char*>>{{"+1.25 dB", "1.25 dB"}, {"-0.01 dB", "-0.01 dB"}, {"3", "3.00 dB"}, {"-12.3 DB", "-12.30 dB"}, {"0 dB", "0.00 dB"}, {"-6.123456789 dB", "-6.13 dB"}}) {
            INFO(given);
            change(f.h, id(now()), AG4_FIELD_REPLAYGAIN_ALBUM, given);
            CHECK(tag_field(f.h, id(now()), AG4_FIELD_REPLAYGAIN_ALBUM) == read);
        }
    }
    SECTION("a stream without either gets the R128 name; in Vorbis the ReplayGain keeps its own") {
        const TagFile g(opus_with({{"TITLE", "T"}}), "song.opus");
        change(g.h, id(tag(g.h, ag4::TagType::VorbisComment)), AG4_FIELD_REPLAYGAIN_TRACK, "-6.50 dB");
        CHECK(items(tag(g.h, ag4::TagType::VorbisComment)).back() == "R128_TRACK_GAIN=-2944");
        const TagFile v(opus_with({{"TITLE", "T"}}, ob::Codec::Vorbis), "song.ogg");
        change(v.h, id(tag(v.h, ag4::TagType::VorbisComment)), AG4_FIELD_REPLAYGAIN_TRACK, "-6.50 dB");
        CHECK(items(tag(v.h, ag4::TagType::VorbisComment)).back() == "REPLAYGAIN_TRACK_GAIN=-6.50 dB");
    }
}
