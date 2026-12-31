// SPDX-License-Identifier: LGPL-2.1-or-later
// The general fields and their priority (concept 9).  The ID3v2 tags are built as models by hand (the ID3v2 reader comes with M2.3b); the
// frame IDs are those of id3.org (ID3v2.3.0 and 2.4.0 frames), the APE keys those of the APE key recommendations (wiki.hydrogenaud.io).
// The two fallback cases are AG3's (AudioGenie3, tests/test_tags_spec.cpp).
#include "catch2/catch_amalgamated.hpp"

#include "formats/aiff_reader.hpp"
#include "formats/flac_reader.hpp"
#include "formats/wav_reader.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "support/flac_builder.hpp"
#include "support/id3v2_builder.hpp"
#include "support/riff_builder.hpp"
#include "tags/fields.hpp"
#include "tags/id3v1.hpp"

#include <algorithm>
#include <string>
#include <vector>

using namespace ag4;
namespace rb = testsupport::riffb;
namespace fb = testsupport::flacb;
namespace ib = id3v2_builder;
using Bytes = std::vector<std::byte>;
using Strings = std::vector<std::string>;

namespace {

Item text_item(const std::string& key, Strings values, const std::string& description = {}) {
    Item i;
    i.key = key;
    i.kind = ItemKind::Text;
    i.texts = std::move(values);
    i.description = description;
    return i;
}

TagInstance id3v2(std::vector<Item> items, TagType type = TagType::Id3v2_3) {
    TagInstance t;
    t.type = type;
    t.items = std::move(items);
    return t;
}

TagInstance ape(std::vector<Item> items) {
    TagInstance t;
    t.type = TagType::Ape2;
    t.items = std::move(items);
    return t;
}

Bytes field(const std::string& s, size_t n) {
    Bytes b;
    for (char c : s.substr(0, n)) b.push_back(static_cast<std::byte>(c));
    b.resize(n, std::byte{0});
    return b;
}

// A real ID3v1 tag through its codec: "Old Title", "Old Artist", "Old Album", "1998", "Old Comment", genre 17 (Rock).
TagInstance old_id3v1() {
    Bytes b = field("TAG", 3);
    for (const Bytes& f : {field("Old Title", 30), field("Old Artist", 30), field("Old Album", 30), field("1998", 4), field("Old Comment", 30)})
        b.insert(b.end(), f.begin(), f.end());
    b.push_back(std::byte{17});
    Budget budget(Limits::defaults());
    return read_id3v1(b, 0, TextFallback::Windows1252, budget);
}

// The model of a builder file through the reader: the general fields of WAV and AIFF are tested on what the readers make of the bytes.
FileModel wav_model(const std::vector<rb::Chunk>& extra, rb::Form form = rb::Form::Riff) {
    std::vector<rb::Chunk> chunks = {rb::fmt_pcm(1, 8000, 16), rb::data(rb::pcm_payload(10, 1, 16))};
    chunks.insert(chunks.end(), extra.begin(), extra.end());
    const rb::Bytes bytes = rb::file(form, chunks);
    const MemorySource src(bytes);
    return read_wav(src, ReaderOptions{});
}

FileModel aiff_model(const std::vector<rb::Chunk>& extra) {
    std::vector<rb::Chunk> chunks = {rb::comm(1, 10, 16, 8000), rb::ssnd(rb::pcm_payload(10, 1, 16, true, true))};
    chunks.insert(chunks.end(), extra.begin(), extra.end());
    const rb::Bytes bytes = rb::file(rb::Form::Aiff, chunks);
    const MemorySource src(bytes);
    return read_aiff(src, ReaderOptions{});
}

rb::Chunk id3_chunk_with_title(const std::string& title) {
    return rb::id3(ib::tag_bytes(3, 0, ib::frame("TIT2", ib::text(std::string(1, '\0') + title), 0, 3)));
}

FileModel model_of(std::vector<TagInstance> tags) {
    FileModel m;
    m.tags = std::move(tags);
    return m;
}

// The model of a builder FLAC file with a Vorbis comment of these fields, behind an optional leading ID3v2 tag.
FileModel flac_model(const std::vector<std::string>& fields, const Bytes& leading = {}) {
    fb::StreamSpec spec;
    spec.total_samples = 100;
    Bytes bytes = leading;
    const Bytes flac = fb::stream_of(fb::audio(spec), {fb::vorbis_comment("the vendor", fields)});
    bytes.insert(bytes.end(), flac.begin(), flac.end());
    const MemorySource src(bytes);
    return read_flac(src, ReaderOptions{});
}

}  // namespace

TEST_CASE("fields: they fall back to ID3v1 when the ID3v2 tag has none of them (AG3)") {
    Item priv;
    priv.key = "PRIV";
    priv.kind = ItemKind::Opaque;
    const FileModel m = model_of({id3v2({priv}), old_id3v1()});
    CHECK(field_values(m, Field::Title) == Strings{"Old Title"});
    CHECK(field_values(m, Field::Artist) == Strings{"Old Artist"});
    CHECK(field_values(m, Field::Album) == Strings{"Old Album"});
    CHECK(field_values(m, Field::Genre) == Strings{"Rock"});
    CHECK(field_values(m, Field::Year) == Strings{"1998"});
    CHECK(field_values(m, Field::Comment) == Strings{"Old Comment"});
}

TEST_CASE("fields: the fallback is per field, not per tag (AG3)") {
    const FileModel m = model_of({id3v2({text_item("TCON", {"Rock"}), text_item("TIT2", {"Dancing with Myself"})}), old_id3v1()});
    CHECK(field_values(m, Field::Genre) == Strings{"Rock"});
    CHECK(field_values(m, Field::Title) == Strings{"Dancing with Myself"});   // not the stale ID3v1 title
    CHECK(field_values(m, Field::Artist) == Strings{"Old Artist"});
    CHECK(field_values(m, Field::Album) == Strings{"Old Album"});
}

TEST_CASE("fields: the order ID3v2, APE, ID3v1, Lyrics3, whatever the order of the tags in the model") {
    TagInstance lyrics;
    lyrics.type = TagType::Lyrics3v2;
    lyrics.items = {text_item("ETT", {"lyrics title"}), text_item("EAR", {"lyrics artist"}), text_item("LYR", {"la la"})};
    const FileModel m = model_of({lyrics, old_id3v1(), ape({text_item("Artist", {"ape artist"})}), id3v2({text_item("TALB", {"v2 album"})})});
    CHECK(field_values(m, Field::Album) == Strings{"v2 album"});      // ID3v2 first
    CHECK(field_values(m, Field::Artist) == Strings{"ape artist"});   // APE before ID3v1
    CHECK(field_values(m, Field::Title) == Strings{"Old Title"});     // ID3v1 before Lyrics3
    CHECK(field_values(m, Field::Lyrics) == Strings{"la la"});        // only Lyrics3 has lyrics
    CHECK(field_values(m, Field::Composer).empty());
}

TEST_CASE("fields: an item with an empty value does not hide the next tag") {
    const FileModel m = model_of({id3v2({text_item("TIT2", {""})}), old_id3v1()});
    CHECK(field_values(m, Field::Title) == Strings{"Old Title"});
}

TEST_CASE("fields: ID3v2 track and disc numbers, year and date, several values") {
    const FileModel m = model_of({id3v2({text_item("TRCK", {"3/12"}), text_item("TPOS", {"1"}), text_item("TDRC", {"2004-05-06"}),
                                         text_item("TPE1", {"One", "Two"})},
                                        TagType::Id3v2_4)});
    CHECK(field_values(m, Field::Track) == Strings{"3"});
    CHECK(field_values(m, Field::TrackTotal) == Strings{"12"});
    CHECK(field_values(m, Field::Disc) == Strings{"1"});
    CHECK(field_values(m, Field::DiscTotal).empty());
    CHECK(field_values(m, Field::Year) == Strings{"2004"});
    CHECK(field_values(m, Field::Date) == Strings{"2004-05-06"});
    CHECK(field_values(m, Field::Artist) == Strings{"One", "Two"});
    // v2.3: TYER is the year
    const FileModel v23 = model_of({id3v2({text_item("TYER", {"1999"})})});
    CHECK(field_values(v23, Field::Year) == Strings{"1999"});
    CHECK(field_values(v23, Field::Date) == Strings{"1999"});
    // v2.3: TDAT (DDMM) and TIME (HHMM) belong to the date (ID3v2.3.0 4.2.1); what is no such number does not
    const auto date = [&](const char* year, const char* day, const char* time) {
        return field_values(model_of({id3v2({text_item("TYER", {year}), text_item("TDAT", {day}), text_item("TIME", {time})})}), Field::Date);
    };
    CHECK(date("2001", "3112", "2359") == Strings{"2001-12-31T23:59"});
    CHECK(date("2001", "3112", "") == Strings{"2001-12-31"});
    CHECK(date("2001", "", "2359") == Strings{"2001"});
    CHECK(date("2001", "3113", "2359") == Strings{"2001"});
    CHECK(date("2001", "3112", "2460") == Strings{"2001-12-31"});
    CHECK(date("2001", "0012", "") == Strings{"2001"});
    CHECK(date("01", "3112", "") == Strings{"01"});
    CHECK(field_values(model_of({id3v2({text_item("TYE", {"2001"}), text_item("TDA", {"3112"}), text_item("TIM", {"2359"})}, TagType::Id3v2_2)}), Field::Date) == Strings{"2001-12-31T23:59"});
}

TEST_CASE("fields: the frame IDs of ID3v2.2") {
    const FileModel m = model_of({id3v2({text_item("TT2", {"two two"}), text_item("TP1", {"artist"}), text_item("TCO", {"(13)"})}, TagType::Id3v2_2)});
    CHECK(field_values(m, Field::Title) == Strings{"two two"});
    CHECK(field_values(m, Field::Artist) == Strings{"artist"});
    CHECK(field_values(m, Field::Genre) == Strings{"Pop"});
}

TEST_CASE("fields: the comment is the one without a description, in any language; a described one never") {
    Item described = text_item("COMM", {"described"}, "iTunNORM");
    described.kind = ItemKind::Comment;
    Item plain = text_item("COMM", {"the comment"});
    plain.kind = ItemKind::Comment;
    plain.language = "deu";
    CHECK(field_values(model_of({id3v2({described, plain})}), Field::Comment) == Strings{"the comment"});
    // a described comment is a value of an application (iTunNORM, MusicMatch_Tempo "None" in five files of the library, found by the comparison
    // with AG3 in M2.5): it is not the comment, even if there is no other (owner, 2026-10-10)
    CHECK(field_values(model_of({id3v2({described})}), Field::Comment).empty());
    Item empty_plain = text_item("COMM", {""});
    empty_plain.kind = ItemKind::Comment;
    CHECK(field_values(model_of({id3v2({empty_plain, described})}), Field::Comment).empty());
    // the ID3v1 comment of the same file is next in the priority
    CHECK(field_values(model_of({id3v2({described}), old_id3v1()}), Field::Comment) == Strings{"Old Comment"});
}

TEST_CASE("fields: lyrics with a description count when there are none without (the description is a content descriptor)") {
    Item described = text_item("USLT", {"the lyrics"}, "Lyrics");
    described.kind = ItemKind::Comment;
    Item plain = text_item("USLT", {"plain lyrics"});
    plain.kind = ItemKind::Comment;
    CHECK(field_values(model_of({id3v2({described})}), Field::Lyrics) == Strings{"the lyrics"});
    CHECK(field_values(model_of({id3v2({described, plain})}), Field::Lyrics) == Strings{"plain lyrics"});
}

TEST_CASE("fields: replay gain from TXXX, the description without case") {
    const FileModel m = model_of({id3v2({text_item("TXXX", {"-6.5 dB"}, "replaygain_track_gain"), text_item("TXXX", {"-7.1 dB"}, "REPLAYGAIN_ALBUM_GAIN")})});
    CHECK(field_values(m, Field::ReplayGainTrack) == Strings{"-6.5 dB"});
    CHECK(field_values(m, Field::ReplayGainAlbum) == Strings{"-7.1 dB"});
}

TEST_CASE("fields: APE keys without case, and the track of an APE tag") {
    const FileModel m = model_of({ape({text_item("TITLE", {"upper"}), text_item("album artist", {"lower"}), text_item("Track", {"7/9"}),
                                       text_item("Year", {"2001-02-03"})})});
    CHECK(field_values(m, Field::Title) == Strings{"upper"});
    CHECK(field_values(m, Field::AlbumArtist) == Strings{"lower"});
    CHECK(field_values(m, Field::Track) == Strings{"7"});
    CHECK(field_values(m, Field::TrackTotal) == Strings{"9"});
    CHECK(field_values(m, Field::Year) == Strings{"2001"});
}

TEST_CASE("resolve_genre: the notations of TCON") {
    CHECK(resolve_genre("(17)") == Strings{"Rock"});
    CHECK(resolve_genre("(17)(6)") == Strings{"Rock", "Grunge"});
    CHECK(resolve_genre("17") == Strings{"Rock"});
    CHECK(resolve_genre("(4)Eurodisco") == Strings{"Eurodisco"});   // the text refines the reference
    CHECK(resolve_genre("((text)") == Strings{"(text)"});           // an escaped parenthesis
    CHECK(resolve_genre("(RX)") == Strings{"Remix"});
    CHECK(resolve_genre("(CR)") == Strings{"Cover"});
    CHECK(resolve_genre("Pop") == Strings{"Pop"});
    CHECK(resolve_genre("(999)") == Strings{"(999)"});              // not in the list: the text as it is
    // 255 is "no genre" in ID3v1: as a reference it gives no genre (TCON "(255)" in two files of the library, found by the comparison with AG3
    // in M2.5; owner, 2026-10-10)
    CHECK(resolve_genre("255").empty());
    CHECK(resolve_genre("(255)").empty());
    CHECK(resolve_genre("(255)Pop") == Strings{"Pop"});
    CHECK(resolve_genre("").empty());
}

// ---- RIFF INFO and AIFF text (Decision 5 of the plan of M2.6a)

TEST_CASE("fields: the id3 chunk of a WAV file wins over its INFO, INFO alone gives its own") {
    const FileModel both = wav_model({id3_chunk_with_title("A"), rb::list("INFO", {rb::zstr("INAM", "B"), rb::zstr("IART", "Artist B")})});
    CHECK(field_values(both, Field::Title) == Strings{"A"});          // ID3v2 first
    CHECK(field_values(both, Field::Artist) == Strings{"Artist B"});   // per field: INFO where the ID3v2 tag has none
    const FileModel info_only = wav_model({rb::list("INFO", {rb::zstr("INAM", "B")})});
    CHECK(field_values(info_only, Field::Title) == Strings{"B"});
}

TEST_CASE("fields: the mappings of LIST/INFO") {
    const FileModel m = wav_model({rb::list("INFO", {rb::zstr("INAM", "Title"), rb::zstr("IART", "Artist"), rb::zstr("IPRD", "Album"),
                                                     rb::zstr("ICRD", "2003-05-01"), rb::zstr("IGNR", "Rock"), rb::zstr("ICMT", "Comment"),
                                                     rb::zstr("ICOP", "(C) 2003"), rb::zstr("ISFT", "Encoder 1.0"),
                                                     rb::zstr("ISRC", "Supplier"), rb::zstr("ITRK", "7")})});
    CHECK(field_values(m, Field::Title) == Strings{"Title"});
    CHECK(field_values(m, Field::Artist) == Strings{"Artist"});
    CHECK(field_values(m, Field::Album) == Strings{"Album"});   // IPRD is the product: the album
    CHECK(field_values(m, Field::Date) == Strings{"2003-05-01"});
    CHECK(field_values(m, Field::Year) == Strings{"2003"});
    CHECK(field_values(m, Field::Genre) == Strings{"Rock"});
    CHECK(field_values(m, Field::Comment) == Strings{"Comment"});
    CHECK(field_values(m, Field::Copyright) == Strings{"(C) 2003"});
    CHECK(field_values(m, Field::Encoder) == Strings{"Encoder 1.0"});
    CHECK(field_values(m, Field::Isrc).empty());          // INFO's ISRC means "source" (the supplier)
    CHECK(field_values(m, Field::Track) == Strings{"7"});   // ITRK and IPRT are not in RIFF 1.0, but FFmpeg, TagLib and the taggers use them
    CHECK(field_values(m, Field::TrackTotal).empty());
    const FileModel part = wav_model({rb::list("INFO", {rb::zstr("ITRK", "9"), rb::zstr("IPRT", "3/12")})});
    CHECK(field_values(part, Field::Track) == Strings{"3"});   // IPRT first
    CHECK(field_values(part, Field::TrackTotal) == Strings{"12"});
    CHECK(field_values(m, Field::AlbumArtist).empty());
    CHECK(field_values(m, Field::Composer).empty());
}

TEST_CASE("fields: INFO keys are exact FOURCCs, and bext, cart and DISP give no field") {
    const FileModel lower = wav_model({rb::list("INFO", {rb::zstr("inam", "lower")})});
    CHECK(field_values(lower, Field::Title).empty());
    rb::BextSpec bext;
    bext.description = "Bext description";
    bext.originator = "Bext originator";
    rb::CartSpec cart;
    cart.title = "Cart title";
    cart.artist = "Cart artist";
    const FileModel m = wav_model({rb::bext(bext), rb::cart(cart), rb::disp(1, rb::Bytes{std::byte{'D'}, std::byte{0}})});
    for (const Field f : {Field::Title, Field::Artist, Field::Comment, Field::Album, Field::Encoder}) CHECK(field_values(m, f).empty());
}

TEST_CASE("fields: AIFF text chunks") {
    const FileModel m = aiff_model({rb::text("NAME", "Name"), rb::text("AUTH", "Author"), rb::text("(c) ", "(c) 1999 Someone"),
                                    rb::text("ANNO", "Annotation"), rb::comt({rb::CommentSpec{1, 0, "Comment one"}, rb::CommentSpec{2, 0, "Comment two"}})});
    CHECK(field_values(m, Field::Title) == Strings{"Name"});
    CHECK(field_values(m, Field::Artist) == Strings{"Author"});
    CHECK(field_values(m, Field::Copyright) == Strings{"(c) 1999 Someone"});
    CHECK(field_values(m, Field::Comment) == Strings{"Comment one"});   // COMT before ANNO, the first comment of it
    CHECK(field_values(m, Field::Album).empty());
    CHECK(field_values(m, Field::Year).empty());
    const FileModel anno = aiff_model({rb::text("NAME", "Name"), rb::text("ANNO", "First annotation"), rb::text("ANNO", "Second annotation")});
    CHECK(field_values(anno, Field::Comment) == Strings{"First annotation"});
    const FileModel none = aiff_model({});
    CHECK(field_values(none, Field::Title).empty());
}

TEST_CASE("fields: an ID3 chunk of an AIFF file wins over its text chunks") {
    const FileModel m = aiff_model({rb::text("NAME", "Name"), id3_chunk_with_title("From ID3")});
    CHECK(field_values(m, Field::Title) == Strings{"From ID3"});
}

TEST_CASE("fields: the order ID3v2, INFO and AIFF text, APE, ID3v1 whatever the order of the tags in the model") {
    TagInstance info;
    info.type = TagType::RiffInfo;
    info.items = {text_item("INAM", {"info"}), text_item("IART", {"info artist"})};
    TagInstance aiff_text;
    aiff_text.type = TagType::AiffText;
    aiff_text.items = {text_item("NAME", {"aiff name"}), text_item("AUTH", {"aiff author"})};
    CHECK(field_values(model_of({old_id3v1(), ape({text_item("Title", {"ape"}), text_item("Album", {"ape album"})}), info}), Field::Title) ==
          Strings{"info"});   // INFO before APE and ID3v1
    CHECK(field_values(model_of({old_id3v1(), ape({text_item("Title", {"ape"}), text_item("Album", {"ape album"})}), info}), Field::Album) ==
          Strings{"ape album"});   // APE before ID3v1
    CHECK(field_values(model_of({info, id3v2({text_item("TIT2", {"v2"})})}), Field::Title) == Strings{"v2"});
    CHECK(field_values(model_of({info, id3v2({text_item("TIT2", {"v2"})}, TagType::Id3v2InContainer)}), Field::Title) == Strings{"v2"});
    CHECK(field_values(model_of({old_id3v1(), aiff_text}), Field::Artist) == Strings{"aiff author"});
    CHECK(field_values(model_of({ape({text_item("Artist", {"ape artist"})}), aiff_text}), Field::Artist) == Strings{"aiff author"});
}

TEST_CASE("fields: the mapping of the Vorbis comment (Xiph names, Picard's tag map)") {
    const FileModel m = flac_model({"TITLE=Title", "ARTIST=Artist", "ALBUM=Album", "ALBUMARTIST=Album Artist", "COMPOSER=Composer", "GENRE=Rock 17",
                                    "DATE=2003-05-01", "TRACKNUMBER=7", "TRACKTOTAL=12", "DISCNUMBER=2", "DISCTOTAL=3", "COMMENT=Comment",
                                    "DESCRIPTION=Description", "LYRICS=La la", "COPYRIGHT=(C) 2003", "ENCODERSETTINGS=-V0", "ENCODEDBY=Someone",
                                    "BPM=120", "ISRC=DEABC0300001", "COMPILATION=1", "REPLAYGAIN_TRACK_GAIN=-6.5 dB",
                                    "REPLAYGAIN_ALBUM_GAIN=-7.5 dB", "Rating=4", "RATING:someone=0.5"});
    REQUIRE(m.format.container == Container::Flac);
    CHECK(field_values(m, Field::Title) == Strings{"Title"});
    CHECK(field_values(m, Field::Artist) == Strings{"Artist"});
    CHECK(field_values(m, Field::Album) == Strings{"Album"});
    CHECK(field_values(m, Field::AlbumArtist) == Strings{"Album Artist"});
    CHECK(field_values(m, Field::Composer) == Strings{"Composer"});
    CHECK(field_values(m, Field::Genre) == Strings{"Rock 17"});   // text as it is
    CHECK(field_values(m, Field::Date) == Strings{"2003-05-01"});
    CHECK(field_values(m, Field::Year) == Strings{"2003"});
    CHECK(field_values(m, Field::Track) == Strings{"7"});
    CHECK(field_values(m, Field::TrackTotal) == Strings{"12"});
    CHECK(field_values(m, Field::Disc) == Strings{"2"});
    CHECK(field_values(m, Field::DiscTotal) == Strings{"3"});
    CHECK(field_values(m, Field::Comment) == Strings{"Comment"});   // COMMENT before DESCRIPTION
    CHECK(field_values(m, Field::Lyrics) == Strings{"La la"});
    CHECK(field_values(m, Field::Copyright) == Strings{"(C) 2003"});
    CHECK(field_values(m, Field::Encoder) == Strings{"-V0"});   // ENCODERSETTINGS before ENCODEDBY
    CHECK(field_values(m, Field::Bpm) == Strings{"120"});
    CHECK(field_values(m, Field::Isrc) == Strings{"DEABC0300001"});
    CHECK(field_values(m, Field::Compilation) == Strings{"1"});
    CHECK(field_values(m, Field::ReplayGainTrack) == Strings{"-6.5 dB"});
    CHECK(field_values(m, Field::ReplayGainAlbum) == Strings{"-7.5 dB"});
    CHECK(field_values(m, Field::Rating) == Strings{"4"});   // as it stands: the scale is that of the program (O2, 2026-12-27)
}

TEST_CASE("fields: Vorbis names are compared without case") {
    const FileModel m = flac_model({"title=Lower", "Artist=Mixed", "aLbUm=Odd", "tracknumber=3/9", "replaygain_track_gain=-1 dB"});
    CHECK(field_values(m, Field::Title) == Strings{"Lower"});
    CHECK(field_values(m, Field::Artist) == Strings{"Mixed"});
    CHECK(field_values(m, Field::Album) == Strings{"Odd"});
    CHECK(field_values(m, Field::Track) == Strings{"3"});
    CHECK(field_values(m, Field::ReplayGainTrack) == Strings{"-1 dB"});
}

TEST_CASE("fields: Vorbis fallbacks and several values") {
    // TOTALTRACKS and TOTALDISCS where TRACKTOTAL and DISCTOTAL are missing
    const FileModel totals = flac_model({"TRACKNUMBER=3", "TOTALTRACKS=11", "DISCNUMBER=1", "TOTALDISCS=2"});
    CHECK(field_values(totals, Field::Track) == Strings{"3"});
    CHECK(field_values(totals, Field::TrackTotal) == Strings{"11"});
    CHECK(field_values(totals, Field::Disc) == Strings{"1"});
    CHECK(field_values(totals, Field::DiscTotal) == Strings{"2"});
    // TRACKTOTAL wins over TOTALTRACKS, which wins over the part behind the slash
    CHECK(field_values(flac_model({"TRACKNUMBER=3/12", "TOTALTRACKS=11", "TRACKTOTAL=10"}), Field::TrackTotal) == Strings{"10"});
    CHECK(field_values(flac_model({"TRACKNUMBER=3/12", "TOTALTRACKS=11"}), Field::TrackTotal) == Strings{"11"});
    const FileModel slash = flac_model({"TRACKNUMBER=3/12", "DISCNUMBER=1/2"});
    CHECK(field_values(slash, Field::Track) == Strings{"3"});
    CHECK(field_values(slash, Field::TrackTotal) == Strings{"12"});
    CHECK(field_values(slash, Field::Disc) == Strings{"1"});
    CHECK(field_values(slash, Field::DiscTotal) == Strings{"2"});
    CHECK(field_values(flac_model({"TRACKNUMBER=3"}), Field::TrackTotal).empty());
    // DESCRIPTION and ENCODEDBY where COMMENT and ENCODERSETTINGS are missing
    const FileModel fallbacks = flac_model({"DESCRIPTION=Described", "ENCODEDBY=Encoded by"});
    CHECK(field_values(fallbacks, Field::Comment) == Strings{"Described"});
    CHECK(field_values(fallbacks, Field::Encoder) == Strings{"Encoded by"});
    // the year is the first four characters of DATE, a shorter DATE is the year as it is
    CHECK(field_values(flac_model({"DATE=1999"}), Field::Year) == Strings{"1999"});
    CHECK(field_values(flac_model({"DATE=99"}), Field::Year) == Strings{"99"});
    // every ARTIST field is a value, in file order; an empty one gives none
    const FileModel artists = flac_model({"ARTIST=One", "TITLE=T", "artist=Two", "ARTIST=", "ARTIST=Three"});
    CHECK(field_values(artists, Field::Artist) == Strings{"One", "Two", "Three"});
    // a repeated name is a list for every text field ("Field names are not required to be unique", Xiph); numbers and the date take the first
    const FileModel lists = flac_model({"GENRE=Rock", "COMPOSER=A", "GENRE=Pop", "COMPOSER=B", "TRACKNUMBER=3", "TRACKNUMBER=4", "DATE=1999",
                                        "DATE=2001", "COMMENT=c1", "DESCRIPTION=d", "COMMENT=c2"});
    CHECK(field_values(lists, Field::Genre) == Strings{"Rock", "Pop"});
    CHECK(field_values(lists, Field::Composer) == Strings{"A", "B"});
    CHECK(field_values(lists, Field::Comment) == Strings{"c1", "c2"});   // COMMENT wins over DESCRIPTION, with both of its values
    CHECK(field_values(lists, Field::Track) == Strings{"3"});
    CHECK(field_values(lists, Field::Date) == Strings{"1999"});
    CHECK(field_values(lists, Field::Year) == Strings{"1999"});
}

TEST_CASE("fields: the vendor of a Vorbis comment is never a field") {
    const FileModel m = flac_model({"TITLE=Title"});
    REQUIRE(m.tags.size() == 1);
    REQUIRE(m.tags[0].type == TagType::VorbisComment);
    bool vendor = false;
    for (const Item& item : m.tags[0].items) vendor = vendor || (item.key.empty() && !item.texts.empty() && item.texts[0] == "the vendor");
    CHECK(vendor);   // it is in the tag ...
    for (int f = 1; f <= static_cast<int>(Field::ReplayGainAlbum); ++f) {   // ... and in no field
        INFO(f);
        for (const std::string& v : field_values(m, static_cast<Field>(f))) CHECK(v != "the vendor");
    }
    CHECK(field_values(flac_model({}), Field::Title).empty());
    CHECK(field_values(flac_model({}), Field::Encoder).empty());
}

TEST_CASE("fields: in a FLAC file the Vorbis comment comes before ID3v2, APE and ID3v1") {
    const Bytes id3 = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::text(std::string(1, '\0') + "A"), 0, 3));
    const FileModel m = flac_model({"TITLE=B"}, id3);
    REQUIRE(m.format.container == Container::Flac);
    bool has_id3 = false;
    for (const TagInstance& t : m.tags) has_id3 = has_id3 || t.type == TagType::Id3v2_3;
    REQUIRE(has_id3);
    CHECK(field_values(m, Field::Title) == Strings{"B"});   // Vorbis first
    // per field: where the Vorbis comment has none, the ID3v2 tag fills in
    Bytes frames = ib::frame("TIT2", ib::text(std::string(1, '\0') + "A"), 0, 3);
    ib::put(frames, ib::frame("TPE1", ib::text(std::string(1, '\0') + "Id3 artist"), 0, 3));
    const FileModel filled = flac_model({"TITLE=B"}, ib::tag_bytes(3, 0, frames));
    CHECK(field_values(filled, Field::Title) == Strings{"B"});
    CHECK(field_values(filled, Field::Artist) == Strings{"Id3 artist"});
    // the order of the tags in a hand-built FLAC model does not matter
    FileModel hand = model_of({old_id3v1(), ape({text_item("Title", {"ape"})}), id3v2({text_item("TIT2", {"v2"})})});
    hand.format.container = Container::Flac;
    TagInstance vorbis;
    vorbis.type = TagType::VorbisComment;
    vorbis.items = {text_item("Title", {"vorbis"})};
    hand.tags.push_back(vorbis);
    CHECK(field_values(hand, Field::Title) == Strings{"vorbis"});
    hand.tags.pop_back();
    CHECK(field_values(hand, Field::Title) == Strings{"v2"});
    // the other containers keep their order: a Vorbis comment is not first there
    FileModel mp3 = model_of({id3v2({text_item("TIT2", {"v2"})}), vorbis});
    mp3.format.container = Container::MpegAudio;
    CHECK(field_values(mp3, Field::Title) == Strings{"v2"});
}

TEST_CASE("fields: YEAR, ALBUM ARTIST and ENCODER only where Picard's name is missing (deviation 7)") {
    // alone: the fallback name gives the field
    const FileModel alone = flac_model({"YEAR=1987", "ALBUM ARTIST=Various", "ENCODER=Lame 3.100"});
    CHECK(field_values(alone, Field::Year) == Strings{"1987"});
    CHECK(field_values(alone, Field::Date) == Strings{"1987"});
    CHECK(field_values(alone, Field::AlbumArtist) == Strings{"Various"});
    CHECK(field_values(alone, Field::Encoder) == Strings{"Lame 3.100"});
    // without case, like every Vorbis name; YEAR gives its first four characters as the year
    const FileModel lower = flac_model({"year=1987-05-01", "album artist=V", "encoder=E"});
    CHECK(field_values(lower, Field::Year) == Strings{"1987"});
    CHECK(field_values(lower, Field::Date) == Strings{"1987-05-01"});
    CHECK(field_values(lower, Field::AlbumArtist) == Strings{"V"});
    CHECK(field_values(lower, Field::Encoder) == Strings{"E"});
    // Picard's names win, whatever the order of the fields
    const FileModel both = flac_model({"YEAR=1987", "DATE=2001-02-03", "ALBUM ARTIST=Blank", "ALBUMARTIST=Joined", "ENCODER=Plain",
                                       "ENCODEDBY=By", "ENCODERSETTINGS=Settings"});
    CHECK(field_values(both, Field::Year) == Strings{"2001"});
    CHECK(field_values(both, Field::Date) == Strings{"2001-02-03"});
    CHECK(field_values(both, Field::AlbumArtist) == Strings{"Joined"});
    CHECK(field_values(both, Field::Encoder) == Strings{"Settings"});
    // ENCODER after ENCODEDBY
    CHECK(field_values(flac_model({"ENCODER=Plain", "ENCODEDBY=By"}), Field::Encoder) == Strings{"By"});
    // several ALBUM ARTIST fields are a list, as ALBUMARTIST
    CHECK(field_values(flac_model({"ALBUM ARTIST=A", "ALBUM ARTIST=B"}), Field::AlbumArtist) == Strings{"A", "B"});
    // other names outside the map stay items only
    const FileModel other = flac_model({"ALBUM_ARTIST=x", "YEAR_=y", "ENCODED-BY=z"});
    CHECK(field_values(other, Field::AlbumArtist).empty());
    CHECK(field_values(other, Field::Year).empty());
    CHECK(field_values(other, Field::Encoder).empty());
}

TEST_CASE("fields: in an MP4 file ilst -> mdta -> QuickTime user data -> 3GPP -> ID32, whatever the order of the tags", "[mp4]") {
    const auto tag = [](TagType type, const std::string& key, const std::string& value) {
        TagInstance t;
        t.type = type;
        t.items = {text_item(key, {value})};
        return t;
    };
    FileModel m;
    m.format.container = Container::Mp4;
    m.tags = {tag(TagType::Id3v2InContainer, "TIT2", "id32"), tag(TagType::Asset3gpp, "titl", "3gpp"), tag(TagType::Mp4Udta, "\xC2\xA9nam", "udta"),
              tag(TagType::Mp4Mdta, "com.apple.quicktime.title", "mdta"), tag(TagType::Mp4Ilst, "\xC2\xA9nam", "ilst")};
    const Strings order = {"ilst", "mdta", "udta", "3gpp", "id32"};
    for (const std::string& expected : order) {
        CAPTURE(expected);
        CHECK(field_values(m, Field::Title) == Strings{expected});
        // without that tag the next one
        m.tags.erase(std::remove_if(m.tags.begin(), m.tags.end(), [&](const TagInstance& t) { return t.items.front().texts.front() == expected; }), m.tags.end());
    }
    // in another container the ID3v2 tag stays first
    m.tags = {tag(TagType::Mp4Ilst, "\xC2\xA9nam", "ilst"), tag(TagType::Id3v2InContainer, "TIT2", "id32")};
    m.format.container = Container::Wav;
    CHECK(field_values(m, Field::Title) == Strings{"id32"});
    m.format.container = Container::Mp4;
    CHECK(field_values(m, Field::Title) == Strings{"ilst"});
}
