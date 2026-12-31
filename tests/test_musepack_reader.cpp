// SPDX-License-Identifier: LGPL-2.1-or-later
// Step 12: the Musepack reader on the files of the reference (tests/data/musepack/vectors.txt).  Every expected value comes from there or from the rules G1 to G9, O1 and O2 of
// docs/formats/musepack.md.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "config/values.hpp"
#include "formats/musepack.hpp"
#include "formats/musepack_reader.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "model/tags.hpp"
#include "session/analyze.hpp"
#include "support/musepack_vectors.hpp"
#include "support/tag_save.hpp"
#include "tags/fields.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace mpcb = testsupport::mpcb;
using ag4::Container;
using ag4::FileModel;
using ag4::TagInstance;
using ag4::TagType;
using tagsave::Bytes;

FileModel read(const Bytes& b) {
    const ag4::MemorySource s{std::span<const std::byte>(b)};
    FileModel m = ag4::read_model(s, "mpc", ag4::ConfigValues(), false);
    CHECK(ag4::layout_is_consistent(m.layout, b.size()));
    CHECK(ag4::layout_covered_bytes(m.layout) == b.size());
    CHECK(ag4::tags_consistent(m, b.size()));
    CHECK(ag4::ranges_valid(m.audio_ranges, b.size()));
    return m;
}

std::string messages(const FileModel& m, ag4::Severity severity = ag4::Severity::Warning) {
    std::string out;
    for (const ag4::Diagnostic& d : m.diagnostics.entries())
        if (d.severity == severity) out += d.text + "\n";
    return out;
}

const TagInstance* tag_of(const FileModel& m, TagType type) {
    const auto it = std::find_if(m.tags.begin(), m.tags.end(), [&](const TagInstance& t) { return t.type == type; });
    return it == m.tags.end() ? nullptr : &*it;
}

std::string joined(std::string a, const std::string& b) { return a.empty() ? b : a + "," + b; }

std::string kinds_of(const FileModel& m) {   // the tags around the audio
    std::string out;
    for (const TagInstance& t : m.tags)
        if (t.position != ag4::TagPosition::Inside) out = joined(out, t.type == TagType::Id3v1 ? "ID3V1" : t.type == TagType::Ape2 ? (t.range.offset == 0 ? "APE_START" : "APE") : "ID3V2");
    return out;
}

std::string gain_of(const FileModel& m) {
    std::string out;
    if (const TagInstance* t = tag_of(m, TagType::MusepackGain))
        for (const ag4::Item& i : t->items) {
            std::string v = i.texts.at(0);
            v.erase(std::remove(v.begin(), v.end(), ' '), v.end());
            out = joined(out, i.key + ":" + v);
        }
    return out;
}

std::string chapters_of(const FileModel& m) {
    std::string out;
    if (const TagInstance* t = tag_of(m, TagType::MusepackChapters))
        for (const ag4::Item& i : t->items) {
            CHECK(i.kind == ag4::ItemKind::Chapter);
            out = joined(out, std::to_string(i.numbers.at(0)) + ":" + std::to_string(i.numbers.at(1)) + ":" + (i.texts.empty() ? "" : i.texts[0]));
        }
    return out;
}

ag4_status status_of(const Bytes& b, std::string* message = nullptr) {
    try {
        (void)read(b);
    } catch (const ag4::Failure& e) {
        if (message) *message = e.what();
        return e.status();
    }
    return AG4_OK;
}

std::string field(const tagsave::Handle& h, int32_t f) {
    char buf[256] = {};
    int32_t needed = 0;
    return ag4_get_field(h.file, f, buf, sizeof buf, &needed, nullptr) == AG4_OK ? std::string(buf) : std::string("<none>");
}

Bytes bytes_of(std::initializer_list<unsigned> v) {
    Bytes out;
    for (const unsigned b : v) out.push_back(static_cast<std::byte>(b));
    return out;
}

ag4::Sv8Step packet_at(const Bytes& b, uint64_t at, ag4::Sv8Packet& p) { return ag4::read_sv8_packet(ag4::MemorySource{std::span<const std::byte>(b)}, at, p); }

}  // namespace

TEST_CASE("musepack: the numbers and the packets of SV8", "[musepack-reader]") {
    using ag4::Sv8Step;
    ag4::Sv8Packet p;
    // the example file of the specification: SH, SO
    const Bytes sh = bytes_of({0x53, 0x48, 0x0F, 0x12, 0xA5, 0xAB, 0x62, 0x08, 0x84, 0xFA, 0xC1, 0x40, 0x00, 0x1B, 0x1B});
    REQUIRE(packet_at(sh, 0, p) == Sv8Step::Packet);
    CHECK((p.is("SH") && p.at == 0 && p.payload == 3 && p.end == 15));
    const ag4::Sv8Header h = ag4::parse_sv8_header(std::span<const std::byte>(sh).subspan(3));
    CHECK(h.crc_ok);
    CHECK((h.samples == 10395840 && h.silence == 0 && h.rate == 44100 && h.channels == 2));
    CHECK(ag4::sv8_number(bytes_of({0x82, 0xC2, 0x83, 0x31})) == std::pair<uint64_t, size_t>{0x5081B1, 4});
    // 9 bytes hold 63 bits, 10 are none
    Bytes n(9, std::byte{0xFF});
    CHECK_FALSE(ag4::sv8_number(n));
    n[8] = std::byte{0x7F};
    CHECK(ag4::sv8_number(n) == std::pair<uint64_t, size_t>{UINT64_MAX >> 1, 9});
    CHECK_FALSE(ag4::sv8_number(Bytes(4, std::byte{0x80})));   // cut

    CHECK(packet_at(bytes_of({'S', 'E', 3}), 0, p) == Sv8Step::Packet);
    CHECK(packet_at(bytes_of({'S', 'E', 2, 0, 0, 0, 0, 0, 0, 0, 0}), 0, p) == Sv8Step::Bad);    // smaller than itself
    CHECK(packet_at(bytes_of({'S', 'e', 3}), 0, p) == Sv8Step::Bad);
    CHECK(packet_at(bytes_of({'A', 'P', 4}), 0, p) == Sv8Step::Cut);
    CHECK(packet_at(bytes_of({'A', 'P', 0x81}), 0, p) == Sv8Step::Cut);
    CHECK(packet_at(bytes_of({'A'}), 0, p) == Sv8Step::Cut);
    CHECK(packet_at(bytes_of({'A'}), 1, p) == Sv8Step::Cut);
    Bytes huge = bytes_of({'A', 'P'});   // 2^63 - 1 bytes, not at offset 0: the end is past what 63 bits hold
    huge.insert(huge.end(), n.begin(), n.end());
    huge.insert(huge.begin(), 100, std::byte{0});
    CHECK(packet_at(huge, 100, p) == Sv8Step::Cut);
}

TEST_CASE("musepack: the texts of the gain", "[musepack-reader]") {
    CHECK(ag4::sv8_gain_text(0x4E8F) == "-13.74 dB");   // 78.56 dB, the example of the specification
    CHECK(ag4::sv8_gain_text(0x3C00) == "4.82 dB");
    CHECK(ag4::sv8_gain_text(1) == "64.82 dB");
    CHECK(ag4::sv8_gain_text(16594) == "0.00 dB");
    CHECK(ag4::sv8_gain_text(0xFFFF) == "-191.18 dB");
    CHECK(ag4::sv7_gain_text(-645) == "-6.45 dB");
    CHECK(ag4::sv7_gain_text(7) == "0.07 dB");
    CHECK(ag4::sv7_gain_text(-32768) == "-327.68 dB");
    CHECK(ag4::sv7_peak_text(32768) == "1.000000");
    CHECK(ag4::sv7_peak_text(1) == "0.000031");
    CHECK(ag4::sv8_peak_text(0x60C1) == "2.100126");
    CHECK(ag4::sv8_peak_text(1) == "0.000031");
}

TEST_CASE("musepack reader: every file of the reference", "[musepack-reader]") {
    CHECK(mpcb::vectors().size() >= 80);
    for (const mpcb::Vector& v : mpcb::vectors()) {
        INFO(v.name);
        if (!v.status.empty()) {
            CHECK(status_of(v.file) == (v.status == "AG4_TRUNCATED" ? AG4_TRUNCATED : v.status == "AG4_INVALID_STRUCTURE" ? AG4_INVALID_STRUCTURE : AG4_UNSUPPORTED_FORMAT));
            continue;
        }
        const FileModel m = read(v.file);
        CHECK(m.format.container == Container::Musepack);
        CHECK(m.format.codec == ag4::Codec::Musepack);
        CHECK(m.format.version == v.number("version"));
        CHECK(m.format.profile == v.number("profile"));
        CHECK(m.audio.channels == v.number("channels"));
        CHECK(m.audio.sample_rate == v.number("rate"));
        CHECK(m.audio.samples == v.number("samples"));
        CHECK(m.audio.samples_exact == (v.number("samples") != 0));
        CHECK(m.audio.encoder_delay == v.number("silence"));
        CHECK((messages(m).find("the checksum of the header") != std::string::npos) == (v.text("crc") != "ok"));
        REQUIRE(m.audio_ranges.ranges.size() == 1);
        CHECK(m.audio_ranges.exact);
        CHECK(m.audio_ranges.ranges[0].offset == v.number("start"));
        CHECK(m.audio_ranges.ranges[0].end() == v.number("end"));
        CHECK(m.audio_cut == (v.number("cut") == 1));
        CHECK(gain_of(m) == v.text("gain"));
        CHECK(chapters_of(m) == v.text("chapters"));
        CHECK(kinds_of(m) == v.text("tags"));
    }
}

TEST_CASE("musepack reader: what is wrong in a file is told", "[musepack-reader]") {
    for (const char* name : {"sv8", "sv8_all_tags", "sv8_chapters_and_tags", "sv8_unknown_packet", "sv8_no_so", "sv8_like_end_in_audio", "sv8_audio_like_id3v1", "sv7", "sv7_all_tags", "sv7_audio_like_id3v1"}) {
        INFO(name);
        CHECK(messages(read(mpcb::file(name))).empty());
    }
    const std::map<std::string, std::string> wanted = {
        {"sv8_crc", "the checksum of the header"}, {"sv8_rate_reserved", "sample rate"}, {"sv8_no_samples", "the duration is unknown"}, {"sv8_only_silence", "silence"},
        {"sv8_no_se", "no end packet"}, {"sv8_cut", "no end packet"}, {"sv8_cut_and_tag", "no end packet"}, {"sv8_bad_key_no_so", "no end packet"}, {"sv8_bad_key_and_junk", "no end packet"}, {"sv8_junk_behind", "50 bytes behind the end packet"},
        {"sv8_chapter_order", "not ascending"}, {"sv8_chapter_short", "a chapter"}, {"sv8_chapter_tag_damaged", "a chapter"}, {"sv8_gain_version_2", "version 2"},
        {"sv7_no_frames", "the duration is unknown"}, {"sv7_last_too_long", "2000 samples"}};
    for (const auto& [name, text] : wanted) {
        INFO(name);
        CHECK(messages(read(mpcb::file(name))).find(text) != std::string::npos);
    }
}

TEST_CASE("musepack reader: a stream version that is not read is named", "[musepack-reader]") {   // G1
    std::string message;
    CHECK(status_of(mpcb::file("sv8_version_9"), &message) == AG4_UNSUPPORTED_FORMAT);
    CHECK(message.find("version 9") != std::string::npos);
    CHECK(status_of(mpcb::file("sv7_version_8"), &message) == AG4_UNSUPPORTED_FORMAT);
    CHECK(message.find("version 8") != std::string::npos);
    CHECK(status_of(tagsave::cat(Bytes(100), mpcb::file("sv8"))) == AG4_UNSUPPORTED_FORMAT);
}

TEST_CASE("musepack reader: a long SV8 file is opened with a few reads, whatever the number of its packets", "[musepack-reader]") {   // G4
    Bytes b = mpcb::file("sv8");
    const FileModel small = read(b);
    // 3,000 packets of 1,000 bytes between SO and ST; the offset of SO has six bytes
    ag4::Sv8Packet so;
    uint64_t at = 4;
    while (true) {
        REQUIRE(packet_at(b, at, so) == ag4::Sv8Step::Packet);
        if (so.is("SO")) break;
        at = so.end;
    }
    Bytes many;
    for (int i = 0; i < 3000; ++i) {
        const Bytes head = bytes_of({'A', 'P', 0x87, 0x68});
        many.insert(many.end(), head.begin(), head.end());
        many.resize(many.size() + 996, static_cast<std::byte>(i));
    }
    uint64_t offset = ag4::sv8_number(std::span<const std::byte>(b).subspan(static_cast<size_t>(so.payload)))->first + many.size();
    for (size_t i = 6; i-- > 0; offset >>= 7) b[static_cast<size_t>(so.payload) + i] = static_cast<std::byte>((offset & 0x7F) | (i == 5 ? 0 : 0x80));
    b.insert(b.begin() + static_cast<std::ptrdiff_t>(so.end), many.begin(), many.end());
    const ag4::MemorySource bytes{std::span<const std::byte>(b)};
    const ag4::CountingSource s(bytes);
    const FileModel m = ag4::read_musepack(s, ag4::ReaderOptions{});
    CHECK(m.audio_ranges.ranges.at(0).length == small.audio_ranges.ranges.at(0).length + many.size());
    CHECK(messages(m).empty());
    CHECK(s.calls() < 20);
}

TEST_CASE("musepack reader: the items of the gain and of the chapters stand where the file has them", "[musepack-reader]") {   // O1, O2
    const Bytes b = mpcb::file("sv8_chapters_and_tags");
    const FileModel m = read(b);
    const TagInstance* gain = tag_of(m, TagType::MusepackGain);
    REQUIRE(gain);
    CHECK(gain->position == ag4::TagPosition::Inside);
    CHECK(gain->range.length == 12);
    REQUIRE(gain->items.size() == 4);
    const auto at = [&](size_t item, size_t i) { return b[static_cast<size_t>(gain->items[item].raw.offset) + i]; };
    CHECK((at(0, 0) == std::byte{0x4E} && at(0, 1) == std::byte{0x8F} && gain->items[0].raw.length == 2));
    CHECK((at(3, 0) == std::byte{0x60} && at(3, 1) == std::byte{0xC1}));
    const TagInstance* chapters = tag_of(m, TagType::MusepackChapters);
    REQUIRE(chapters);
    REQUIRE(chapters->items.size() == 3);
    CHECK(chapters->items[0].key == "CT");
    REQUIRE(chapters->items[0].children.size() == 2);
    CHECK(chapters->items[0].children[0].key == "Track");
    CHECK(chapters->items[0].children[0].texts == std::vector<std::string>{"1/3"});
    CHECK(chapters->items[2].texts.empty());   // no title
    CHECK(chapters->range.offset == chapters->items[0].raw.offset);
    CHECK(chapters->range.end() == chapters->items[2].raw.end());
    CHECK_FALSE(chapters->damaged);

    const FileModel seven = read(mpcb::file("sv7_gain"));
    const TagInstance* g7 = tag_of(seven, TagType::MusepackGain);
    REQUIRE(g7);
    CHECK((g7->range.offset == 12 && g7->range.length == 8));
    CHECK(g7->items.at(0).raw.offset == 14);   // the gain stands behind its peak
    CHECK(g7->items.at(1).raw.offset == 12);
    CHECK(tag_of(read(mpcb::file("sv7")), TagType::MusepackGain) == nullptr);
}

TEST_CASE("musepack reader: the gain of the stream is the last source of the two fields", "[musepack-reader]") {   // O2
    const FileModel m = read(mpcb::file("sv8_gain"));
    CHECK(ag4::field_values(m, ag4::Field::ReplayGainTrack) == std::vector<std::string>{"-13.74 dB"});
    CHECK(ag4::field_values(m, ag4::Field::ReplayGainAlbum) == std::vector<std::string>{"4.82 dB"});
    CHECK(ag4::field_values(m, ag4::Field::Title).empty());
    const tagsave::TagFile s(mpcb::file("sv8_all_tags"), "song.mpc");
    CHECK(field(s.h, AG4_FIELD_REPLAYGAIN_TRACK) == "<none>");
}

TEST_CASE("musepack reader: through the C API: the properties, the order of the tags and the digest", "[musepack-reader]") {
    ag4_capabilities_info caps{};
    caps.struct_size = sizeof caps;
    REQUIRE(ag4_capabilities(&caps) == AG4_OK);
    CHECK((caps.formats & AG4_CAP_FORMAT_MUSEPACK) != 0);
    CHECK(AG4_CAP_FORMAT_MUSEPACK == 16384);
    const tagsave::TagFile s(mpcb::file("sv8_all_tags"), "song.mpc");
    ag4_identity id{};
    id.struct_size = sizeof id;
    REQUIRE(ag4_get_identity(s.h.file, &id, nullptr) == AG4_OK);
    CHECK(id.container == AG4_CONTAINER_MUSEPACK);
    ag4_audio_properties a{};
    a.struct_size = sizeof a;
    REQUIRE(ag4_get_audio_properties(s.h.file, &a, nullptr) == AG4_OK);
    CHECK(a.sample_rate == 44100);
    CHECK(a.duration_ms == 2267);
    CHECK(a.bitrate_average == 252 * 8 * 44100 / 100000);
    CHECK(field(s.h, AG4_FIELD_TITLE) == "Old title");   // G9: APE, then ID3v2, ID3v1
    const tagsave::TagFile v2(mpcb::file("sv8_id3v2"), "song.mpc");
    CHECK(field(v2.h, AG4_FIELD_TITLE) == "ID3v2 title");
    const tagsave::TagFile many(mpcb::file("sv8_many_samples"), "song.mpc");   // 2^63 - 1 samples
    REQUIRE(ag4_get_audio_properties(many.h.file, &a, nullptr) == AG4_OK);
    CHECK(a.duration_ms > 0);

    const auto digest = [](const tagsave::Handle& h) {   // G7
        std::vector<uint8_t> out(32);
        int32_t scheme = 0;
        REQUIRE(ag4_audio_digest(h.file, AG4_DIGEST_SHA256, nullptr, out.data(), 32, &scheme, nullptr) == AG4_OK);
        return out;
    };
    const tagsave::TagFile plain(mpcb::file("sv8"), "song.mpc"), junk(mpcb::file("sv8_junk_behind"), "song.mpc"), other(mpcb::file("sv8_gain"), "song.mpc");
    CHECK(digest(s.h) == digest(plain.h));
    CHECK(digest(junk.h) == digest(plain.h));
    CHECK(digest(other.h) != digest(plain.h));
}

TEST_CASE("musepack reader: a cover in a chapter is a picture of the file", "[musepack-reader]") {   // O1
    Bytes b = mpcb::file("sv8_chapters");
    // the item "Track" "3/3" of the last chapter becomes "Cover Art (Front)": rebuilt by hand as a CT packet in front of SE
    const std::string key = "Cover Art (Front)", value = std::string("a.png") + '\0' + "\x89PNG\r\n\x1a\n";
    Bytes item = bytes_of({static_cast<unsigned>(value.size()), 0, 0, 0, 2, 0, 0, 0});
    for (const char c : key + '\0' + value) item.push_back(static_cast<std::byte>(c));
    Bytes tag = bytes_of({0xD0, 7, 0, 0, static_cast<unsigned>(item.size()), 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0xA0, 0, 0, 0, 0, 0, 0, 0, 0});
    Bytes ct = bytes_of({'C', 'T', static_cast<unsigned>(3 + 1 + 4 + tag.size() + item.size()), 9, 0, 0, 0, 0});
    ct.insert(ct.end(), tag.begin(), tag.end());
    ct.insert(ct.end(), item.begin(), item.end());
    b.insert(b.end() - 3, ct.begin(), ct.end());
    const FileModel m = read(b);
    REQUIRE(m.pictures.size() == 1);
    CHECK(m.pictures[0].type == ag4::PictureType::FrontCover);
    CHECK(m.pictures[0].description == "a.png");
    CHECK(m.pictures[0].size == 8);
    const TagInstance* chapters = tag_of(m, TagType::MusepackChapters);
    REQUIRE(chapters);
    CHECK(chapters->items.size() == 4);
    CHECK(m.pictures[0].item_id == chapters->items[3].children.at(0).id);
}
