// SPDX-License-Identifier: LGPL-2.1-or-later
// Step 11: the TTA reader on the files of the reference (tests/data/tta/vectors.txt).  Every expected value comes from there or from the rules G1 to G8, O2 and O3 of
// docs/formats/tta.md.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "model/tags.hpp"
#include "session/analyze.hpp"
#include "support/tag_save.hpp"
#include "support/tta_vectors.hpp"

#include <ag4/ag4.h>

#include <map>
#include <string>
#include <vector>

namespace {

namespace ttab = testsupport::ttab;
using ag4::Container;
using ag4::FileModel;
using tagsave::Bytes;

FileModel read(const Bytes& b, const std::string& hint = "tta") {
    const ag4::MemorySource s{std::span<const std::byte>(b)};
    FileModel m = ag4::read_model(s, hint, ag4::ConfigValues(), false);
    CHECK(ag4::layout_is_consistent(m.layout, b.size()));
    CHECK(ag4::layout_covered_bytes(m.layout) == b.size());
    CHECK(ag4::tags_consistent(m, b.size()));
    CHECK(ag4::ranges_valid(m.audio_ranges, b.size()));
    return m;
}

std::string warnings(const FileModel& m, ag4::Severity severity = ag4::Severity::Warning) {
    std::string out;
    for (const ag4::Diagnostic& d : m.diagnostics.entries())
        if (d.severity == severity) out += d.text + "\n";
    return out;
}

std::string kinds_of(const FileModel& m) {
    std::string out;
    for (const ag4::TagInstance& t : m.tags) {
        if (!out.empty()) out += ',';
        out += t.type == ag4::TagType::Id3v1 ? "ID3V1" : t.type == ag4::TagType::Ape2 ? (t.range.offset == 0 ? "APE_START" : "APE") : "ID3V2";
    }
    return out;
}

std::string field(const tagsave::Handle& h, int32_t f) {
    char buf[256] = {};
    int32_t needed = 0;
    return ag4_get_field(h.file, f, buf, sizeof buf, &needed, nullptr) == AG4_OK ? std::string(buf) : std::string("<none>");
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

}  // namespace

TEST_CASE("tta reader: every file of the reference", "[tta-reader]") {
    CHECK(ttab::vectors().size() >= 40);
    for (const ttab::Vector& v : ttab::vectors()) {
        INFO(v.name);
        if (!v.status.empty()) {
            CHECK(status_of(v.file) == (v.status == "AG4_TRUNCATED" ? AG4_TRUNCATED : AG4_UNSUPPORTED_FORMAT));
            continue;
        }
        const FileModel m = read(v.file);
        CHECK(m.format.container == Container::Tta);
        CHECK(m.format.codec == ag4::Codec::Tta);
        CHECK(m.format.version == 1);
        CHECK(m.format.profile == v.number("format"));
        CHECK(m.audio.channels == v.number("channels"));
        CHECK(m.audio.bits_per_sample == v.number("bits"));
        CHECK(m.audio.sample_rate == v.number("rate"));
        CHECK(m.audio.samples == (v.number("frames") ? v.number("samples") : 0));   // G4
        CHECK(m.audio.samples_exact == (v.number("frames") != 0));
        REQUIRE(m.audio_ranges.ranges.size() == 1);
        CHECK(m.audio_ranges.exact);
        CHECK(m.audio_ranges.ranges[0].offset == v.number("start"));
        CHECK(m.audio_ranges.ranges[0].end() == v.number("end"));
        CHECK(m.audio_cut == (v.number("cut") == 1));
        CHECK(kinds_of(m) == v.text("tags"));
    }
}

TEST_CASE("tta reader: what is wrong in a file is told", "[tta-reader]") {
    CHECK(warnings(read(ttab::file("plain"))).empty());
    CHECK(warnings(read(ttab::file("all_tags"))).empty());
    CHECK(warnings(read(ttab::file("frame_like_ape_and_tag"))).empty());
    const std::map<std::string, std::string> wanted = {
        {"header_crc", "the checksum of the header"}, {"table_crc", "the checksum of the seek table"}, {"no_rate", "the duration is unknown"}, {"no_samples", "the duration is unknown"},
        {"junk_behind", "50 bytes behind the last frame"}, {"cut_table", "the seek table is cut"}, {"many_frames", "the seek table is cut"}, {"cut_table_and_tag", "the seek table is cut"},
        {"cut_frame", "the frames are cut"}, {"cut_frame_and_tag", "the frames are cut"}, {"sizes_beyond", "the frames are cut"}, {"format_3", "audio format 3"},
        {"no_channels", "0 channels"}, {"no_bits", "0 bits per sample"}};
    for (const auto& [name, text] : wanted) {
        INFO(name);
        CHECK(warnings(read(ttab::file(name))).find(text) != std::string::npos);
    }
    CHECK(warnings(read(ttab::file("encrypted"))).empty());   // O3: an info
    CHECK(warnings(read(ttab::file("encrypted")), ag4::Severity::Info).find("encrypted") != std::string::npos);
}

TEST_CASE("tta reader: TTA2 is named, and no other bytes in front are skipped", "[tta-reader]") {
    std::string message;
    CHECK(status_of(ttab::file("tta2"), &message) == AG4_UNSUPPORTED_FORMAT);
    CHECK(message.find("TTA2") != std::string::npos);
    CHECK(status_of(tagsave::cat(Bytes(100), ttab::file("plain"))) == AG4_UNSUPPORTED_FORMAT);   // G1
}

TEST_CASE("tta reader: a rate and a channel count the interface cannot carry", "[tta-reader]") {
    Bytes b = ttab::file("plain");
    b[13] = std::byte{0xFF};   // the rate: above 2^31
    CHECK(warnings(read(b)).find("above 2147483647") != std::string::npos);
    CHECK(read(b).audio.samples == 0);
    b = ttab::file("plain");
    b[7] = std::byte{1};   // 258 channels
    CHECK(warnings(read(b)).find("258 channels") != std::string::npos);
    CHECK(read(b).audio.channels == 0);
}

TEST_CASE("tta reader: through the C API: the properties, the ranges, the order of the tags and the digest", "[tta-reader]") {
    ag4_capabilities_info caps{};
    caps.struct_size = sizeof caps;
    REQUIRE(ag4_capabilities(&caps) == AG4_OK);
    CHECK((caps.formats & AG4_CAP_FORMAT_TTA) != 0);
    const tagsave::TagFile s(ttab::file("all_tags"), "song.tta");
    ag4_identity id{};
    id.struct_size = sizeof id;
    REQUIRE(ag4_get_identity(s.h.file, &id, nullptr) == AG4_OK);
    CHECK(id.container == AG4_CONTAINER_TTA);
    ag4_audio_properties a{};
    a.struct_size = sizeof a;
    REQUIRE(ag4_get_audio_properties(s.h.file, &a, nullptr) == AG4_OK);
    CHECK(a.sample_rate == 8000);
    CHECK(a.duration_ms == 2500);
    CHECK(a.bitrate_average == 158 * 8 * 8000 / 20000);
    CHECK(field(s.h, AG4_FIELD_TITLE) == "Old title");   // G8: APE, then ID3v2, ID3v1
    const tagsave::TagFile v2(ttab::file("id3v2"), "song.tta");
    CHECK(field(v2.h, AG4_FIELD_TITLE) == "ID3v2 title");

    const auto digest = [](const tagsave::Handle& h) {   // G7
        std::vector<uint8_t> out(32);
        int32_t scheme = 0;
        REQUIRE(ag4_audio_digest(h.file, AG4_DIGEST_SHA256, nullptr, out.data(), 32, &scheme, nullptr) == AG4_OK);
        return out;
    };
    const tagsave::TagFile plain(ttab::file("plain"), "song.tta"), junk(ttab::file("junk_behind"), "song.tta"), other(ttab::file("one_frame"), "song.tta");
    CHECK(digest(s.h) == digest(plain.h));
    CHECK(digest(junk.h) == digest(plain.h));
    CHECK(digest(other.h) != digest(plain.h));
}
