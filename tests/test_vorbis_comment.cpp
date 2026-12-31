// SPDX-License-Identifier: LGPL-2.1-or-later
// The Vorbis comment of a native FLAC stream against RFC 9639 8.6 and the Xiph comment specification: the vendor string, the fields, the broken
// forms and the channel mask field of 8.6.2.  The inputs come from the builder (tests/support/flac_builder.hpp, itself checked against ffprobe and
// libFLAC) or are the bytes of RFC 9639 appendix D example 2; expected values come from the RFC and from the parameters given to the builder.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "support/flac_builder.hpp"
#include "tags/vorbis_comment.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace fb = testsupport::flacb;
using namespace ag4;

namespace {

constexpr uint64_t kAt = 1000;   // where the comment pretends to start in the file

struct Result {
    TagInstance tag;
    std::vector<PictureInfo> pictures;
    Diagnostics diagnostics;
};

Result read(const fb::Bytes& payload, const Limits& limits = Limits::defaults(), TextFallback fallback = TextFallback::Windows1252) {
    Result r;
    ag4::Budget budget(limits);
    VorbisCommentRead v = read_vorbis_comment(payload, kAt, fallback, limits, budget, r.diagnostics);
    r.tag = std::move(v.tag);
    r.pictures = std::move(v.pictures);
    return r;
}

Result read(const std::string& vendor, const std::vector<std::string>& fields) { return read(fb::vorbis_comment(vendor, fields).payload); }

bool has_diagnostic(const Diagnostics& d, Severity severity, const std::string& part) {
    return std::any_of(d.entries().begin(), d.entries().end(),
                       [&](const Diagnostic& e) { return e.severity == severity && e.text.find(part) != std::string::npos; });
}

fb::Bytes from_hex(const std::string& text) {
    fb::Bytes out;
    int pending = -1;
    for (char c : text) {
        int v;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        else continue;
        if (pending < 0) {
            pending = v;
        } else {
            out.push_back(static_cast<std::byte>(pending * 16 + v));
            pending = -1;
        }
    }
    return out;
}

std::optional<uint32_t> mask_of(const std::string& name, const std::string& value) {
    return vorbis_channel_mask(read("v", {name + "=" + value}).tag);
}

constexpr const char* kMask = "WAVEFORMATEXTENSIBLE_CHANNEL_MASK";

}  // namespace

TEST_CASE("Vorbis comment: the vendor string is the first item with an empty key", "[vorbis-comment]") {
    const Result r = read("AG4 test vendor", {});
    REQUIRE(r.tag.items.size() == 1);
    const Item& v = r.tag.items[0];
    CHECK(v.key.empty());
    CHECK(v.kind == ItemKind::Text);
    CHECK(v.texts == std::vector<std::string>{"AG4 test vendor"});
    CHECK(v.encoding == Encoding::Utf8);
    CHECK(v.raw.offset == kAt);
    CHECK(v.raw.length == 4 + 15);
    CHECK(r.tag.type == TagType::VorbisComment);
    CHECK(r.tag.position == TagPosition::Inside);
    CHECK(r.tag.range.offset == kAt);
    CHECK(r.tag.range.length == 4 + 15 + 4);
    CHECK_FALSE(r.tag.damaged);
    CHECK(r.diagnostics.entries().empty());
}

TEST_CASE("Vorbis comment: an empty vendor string and no fields", "[vorbis-comment]") {
    const Result r = read("", {});
    REQUIRE(r.tag.items.size() == 1);
    CHECK(r.tag.items[0].texts == std::vector<std::string>{""});
    CHECK_FALSE(r.tag.damaged);
}

TEST_CASE("Vorbis comment: fields keep their name as stored and repeat", "[vorbis-comment]") {
    const Result r = read("v", {"TITLE=Title", "ARTIST=Artist One", "artist=Artist Two", "ALBUM=Album"});
    REQUIRE(r.tag.items.size() == 5);
    CHECK(r.tag.items[1].key == "TITLE");
    CHECK(r.tag.items[1].texts == std::vector<std::string>{"Title"});
    CHECK(r.tag.items[2].key == "ARTIST");
    CHECK(r.tag.items[2].texts == std::vector<std::string>{"Artist One"});
    CHECK(r.tag.items[3].key == "artist");   // no case change
    CHECK(r.tag.items[3].texts == std::vector<std::string>{"Artist Two"});
    CHECK(r.tag.items[4].key == "ALBUM");
    for (size_t k = 1; k < r.tag.items.size(); ++k) {
        CHECK(r.tag.items[k].kind == ItemKind::Text);
        CHECK(r.tag.items[k].encoding == Encoding::Utf8);
    }
    CHECK(r.diagnostics.entries().empty());
}

TEST_CASE("Vorbis comment: the raw range of every item is its length field and the field, inside the tag", "[vorbis-comment]") {
    const std::vector<std::string> fields = {"TITLE=Title", "A=", "ARTIST=\xC3\x9C" "ber"};
    const Result r = read("vendor!", fields);
    REQUIRE(r.tag.items.size() == 4);
    uint64_t at = kAt + 4 + 7 + 4;   // behind the vendor and the count
    CHECK(r.tag.items[0].raw.offset == kAt);
    CHECK(r.tag.items[0].raw.length == 4 + 7);
    for (size_t k = 0; k < fields.size(); ++k) {
        CHECK(r.tag.items[k + 1].raw.offset == at);
        CHECK(r.tag.items[k + 1].raw.length == 4 + fields[k].size());
        at += 4 + fields[k].size();
    }
    for (const Item& i : r.tag.items) {
        CHECK(i.raw.offset >= r.tag.range.offset);
        CHECK(i.raw.offset + i.raw.length <= r.tag.range.offset + r.tag.range.length);
    }
    CHECK(at == r.tag.range.offset + r.tag.range.length);
}

TEST_CASE("Vorbis comment: RFC 9639 appendix D example 2 (a Hebrew title)", "[vorbis-comment]") {
    // The payload of the VORBIS_COMMENT block of the example file: vendor "reference libFLAC 1.3.3 20190804", one field TITLE=<shalom in Hebrew>.
    const fb::Bytes payload = from_hex(
        "2000 0000 7265 6665 7265 6e63 6520 6c69 6246 4c41 4320 312e 332e 3320 3230 3139 3038 3034 0100 0000"
        "0e00 0000 5449 544c 453d d7a9 d79c d795 d79d");
    REQUIRE(payload.size() == 0x3a);
    const Result r = read(payload);
    REQUIRE(r.tag.items.size() == 2);
    CHECK(r.tag.items[0].texts == std::vector<std::string>{"reference libFLAC 1.3.3 20190804"});
    CHECK(r.tag.items[1].key == "TITLE");
    CHECK(r.tag.items[1].texts == std::vector<std::string>{"\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D"});
    CHECK_FALSE(r.tag.damaged);
    CHECK(r.diagnostics.entries().empty());
}

TEST_CASE("Vorbis comment: the value is split at the first equals sign", "[vorbis-comment]") {
    const Result r = read("v", {"FORMULA=a=b=c", "X==", "Y=\xE2\x82\xAC"});
    REQUIRE(r.tag.items.size() == 4);
    CHECK(r.tag.items[1].key == "FORMULA");
    CHECK(r.tag.items[1].texts == std::vector<std::string>{"a=b=c"});
    CHECK(r.tag.items[2].key == "X");
    CHECK(r.tag.items[2].texts == std::vector<std::string>{"="});
    CHECK(r.tag.items[3].texts == std::vector<std::string>{"\xE2\x82\xAC"});
}

TEST_CASE("Vorbis comment: an empty value is an item with one empty text", "[vorbis-comment]") {
    const Result r = read("v", {"COMMENT="});
    REQUIRE(r.tag.items.size() == 2);
    CHECK(r.tag.items[1].key == "COMMENT");
    CHECK(r.tag.items[1].kind == ItemKind::Text);
    CHECK(r.tag.items[1].texts == std::vector<std::string>{""});
    CHECK(r.diagnostics.entries().empty());
}

// ---- deviation 2a (owner, 2026-10-11): a value that is not UTF-8 is read with the text fallback as a whole

TEST_CASE("Vorbis comment: a value that is not UTF-8 is read as Windows-1252, with a warning that names the field", "[vorbis-comment]") {
    const Result r = read("v", {"TITLE=Caf\xE9", "ARTIST=fine"});
    REQUIRE(r.tag.items.size() == 3);
    CHECK(r.tag.items[1].texts == std::vector<std::string>{"Caf\xC3\xA9"});
    CHECK(r.tag.items[2].texts == std::vector<std::string>{"fine"});
    REQUIRE(r.diagnostics.entries().size() == 1);
    CHECK(r.diagnostics.entries()[0].severity == Severity::Warning);
    CHECK(r.diagnostics.entries()[0].structure_path.find("TITLE") != std::string::npos);
    CHECK(r.diagnostics.entries()[0].text.find("Windows-1252") != std::string::npos);
    CHECK(r.diagnostics.entries()[0].position == kAt + 4 + 1 + 4);   // the length field of the first field
    CHECK(r.tag.items[1].raw.length == 4 + 10);                       // the raw bytes are unchanged
    CHECK_FALSE(r.tag.damaged);
}

TEST_CASE("Vorbis comment: the DESCRIPTION of the library file Symphony No.6 (A9 20 4D 75 73 69)", "[vorbis-comment]") {
    // a value as an old tagger wrote it: the copyright sign of Windows-1252/ISO 8859-1 (0xA9), not UTF-8 (C2 A9)
    const Result r = read("v", {std::string("DESCRIPTION=\xA9 Musi")});
    REQUIRE(r.tag.items.size() == 2);
    CHECK(r.tag.items[1].texts == std::vector<std::string>{"\xC2\xA9 Musi"});   // the copyright sign
    CHECK(r.diagnostics.entries().size() == 1);
}

TEST_CASE("Vorbis comment: the value is decoded as a whole: valid UTF-8 inside it is read as the fallback too", "[vorbis-comment]") {
    // e-acute in UTF-8 (C3 A9) and a stray 0xE9: one encoding for the whole value, as Decision 2a says
    const Result r = read("v", {"TITLE=\xC3\xA9 \xE9"});
    CHECK(r.tag.items[1].texts == std::vector<std::string>{"\xC3\x83\xC2\xA9 \xC3\xA9"});
}

TEST_CASE("Vorbis comment: the fallback of the configuration decides", "[vorbis-comment]") {
    const fb::Bytes payload = fb::vorbis_comment("v", {"TITLE=\x80 \xE9"}).payload;
    SECTION("Windows-1252: 0x80 is the euro sign") {
        const Result r = read(payload, Limits::defaults(), TextFallback::Windows1252);
        CHECK(r.tag.items[1].texts == std::vector<std::string>{"\xE2\x82\xAC \xC3\xA9"});
    }
    SECTION("ISO 8859-1: 0x80 is the control character U+0080") {
        const Result r = read(payload, Limits::defaults(), TextFallback::Latin1);
        CHECK(r.tag.items[1].texts == std::vector<std::string>{"\xC2\x80 \xC3\xA9"});
        CHECK(has_diagnostic(r.diagnostics, Severity::Warning, "ISO 8859-1"));
    }
    SECTION("UTF-8 strict: no other encoding, the invalid bytes become U+FFFD; the comment is not refused") {
        const Result r = read(payload, Limits::defaults(), TextFallback::Utf8Strict);
        CHECK(r.tag.items[1].texts == std::vector<std::string>{"\xEF\xBF\xBD \xEF\xBF\xBD"});
        CHECK(has_diagnostic(r.diagnostics, Severity::Warning, "U+FFFD"));
    }
}

TEST_CASE("Vorbis comment: a vendor string that is not UTF-8", "[vorbis-comment]") {
    const Result r = read("old \xFF vendor", {});
    REQUIRE(r.tag.items.size() == 1);
    CHECK(r.tag.items[0].texts == std::vector<std::string>{"old \xC3\xBF vendor"});
    CHECK(has_diagnostic(r.diagnostics, Severity::Warning, "vendor"));
}

TEST_CASE("Vorbis comment: valid UTF-8 gives no warning", "[vorbis-comment]") {
    const Result r = read("v\xC3\xA9", {"TITLE=Caf\xC3\xA9"});
    CHECK(r.tag.items[1].texts == std::vector<std::string>{"Caf\xC3\xA9"});
    CHECK(r.diagnostics.entries().empty());
}

TEST_CASE("Vorbis comment: a field without equals sign is an opaque item with a warning", "[vorbis-comment]") {
    const Result r = read("v", {"NOEQUALS", "TITLE=T"});
    REQUIRE(r.tag.items.size() == 3);
    CHECK(r.tag.items[1].kind == ItemKind::Opaque);
    CHECK(r.tag.items[1].key == "NOEQUALS");
    CHECK(r.tag.items[1].texts.empty());
    CHECK(r.tag.items[1].raw.length == 4 + 8);
    CHECK(r.tag.items[2].kind == ItemKind::Text);
    CHECK(has_diagnostic(r.diagnostics, Severity::Warning, "no \"=\""));
    CHECK_FALSE(r.tag.damaged);
}

TEST_CASE("Vorbis comment: an empty field and a field with an empty name are opaque", "[vorbis-comment]") {
    const Result r = read("v", {"", "=value"});
    REQUIRE(r.tag.items.size() == 3);
    CHECK(r.tag.items[1].kind == ItemKind::Opaque);
    CHECK(r.tag.items[1].key.empty() == true);   // an empty field: nothing to name
    CHECK(r.tag.items[2].kind == ItemKind::Opaque);
    CHECK(r.tag.items[2].key == "=value");       // never confused with the vendor string (the only item with an empty key and kind Text)
    CHECK(has_diagnostic(r.diagnostics, Severity::Warning, "empty name"));
}

TEST_CASE("Vorbis comment: a name outside 0x20-0x7E is kept with a warning", "[vorbis-comment]") {
    const Result r = read("v", {"TI\x7F" "TLE=x", "NA\x01ME=y", "OK NAME=z"});
    REQUIRE(r.tag.items.size() == 4);
    CHECK(r.tag.items[1].kind == ItemKind::Text);
    CHECK(r.tag.items[1].key == "TI\x7F" "TLE");
    CHECK(r.tag.items[1].texts == std::vector<std::string>{"x"});
    CHECK(r.tag.items[2].key == "NA\x01ME");
    CHECK(r.tag.items[3].key == "OK NAME");   // a blank is inside the alphabet
    CHECK(r.diagnostics.entries().size() == 2);
    CHECK(has_diagnostic(r.diagnostics, Severity::Warning, "0x20-0x7E"));
    CHECK_FALSE(r.tag.damaged);
}

TEST_CASE("Vorbis comment: a name with a byte above 0x7E is kept with a warning", "[vorbis-comment]") {
    const Result r = read("v", {"T\xC3\x84ITEL=x"});
    REQUIRE(r.tag.items.size() == 2);
    CHECK(r.tag.items[1].kind == ItemKind::Text);
    CHECK(r.tag.items[1].key == "T\xC3\x84ITEL");
    CHECK(has_diagnostic(r.diagnostics, Severity::Warning, "0x20-0x7E"));
}

TEST_CASE("Vorbis comment: a length that runs past the bytes ends the walk", "[vorbis-comment]") {
    fb::Bytes p = fb::vorbis_comment("v", {"A=first", "B=second value"}).payload;
    p.resize(p.size() - 3);   // the last field is cut
    const Result r = read(p);
    REQUIRE(r.tag.items.size() == 2);   // the vendor and the first field
    CHECK(r.tag.items[1].key == "A");
    CHECK(r.tag.damaged);
    CHECK(has_diagnostic(r.diagnostics, Severity::Warning, "runs past"));
}

TEST_CASE("Vorbis comment: a field length of 4 GiB - 1 does not overflow", "[vorbis-comment]") {
    fb::Bytes p = fb::vorbis_comment("v", {"A=b"}).payload;
    const size_t length_at = 4 + 1 + 4;
    for (size_t k = 0; k < 4; ++k) p[length_at + k] = std::byte{0xFF};
    const Result r = read(p);
    REQUIRE(r.tag.items.size() == 1);
    CHECK(r.tag.damaged);
}

TEST_CASE("Vorbis comment: a vendor length past the bytes", "[vorbis-comment]") {
    fb::Bytes p = fb::vorbis_comment("vendor", {}).payload;
    p[0] = std::byte{200};
    const Result r = read(p);
    CHECK(r.tag.items.empty());
    CHECK(r.tag.damaged);
    CHECK(has_diagnostic(r.diagnostics, Severity::Warning, "vendor"));
}

TEST_CASE("Vorbis comment: too short for a vendor length, for the count", "[vorbis-comment]") {
    const Result a = read(fb::Bytes{std::byte{1}, std::byte{0}});
    CHECK(a.tag.items.empty());
    CHECK(a.tag.damaged);
    fb::Bytes p = fb::vorbis_comment("vendor", {}).payload;
    p.resize(4 + 6 + 2);   // the count is cut
    const Result b = read(p);
    REQUIRE(b.tag.items.size() == 1);
    CHECK(b.tag.damaged);
    const Result c = read(fb::Bytes{});
    CHECK(c.tag.items.empty());
    CHECK(c.tag.damaged);
}

TEST_CASE("Vorbis comment: a count larger than the fields present", "[vorbis-comment]") {
    const Result r = read(fb::vorbis_comment("v", {"A=b", "C=d"}, 5).payload);
    REQUIRE(r.tag.items.size() == 3);
    CHECK(r.tag.damaged);
    CHECK(has_diagnostic(r.diagnostics, Severity::Warning, "fewer fields"));
}

TEST_CASE("Vorbis comment: a count smaller than the fields present leaves trailing bytes", "[vorbis-comment]") {
    const fb::Bytes p = fb::vorbis_comment("v", {"A=b", "C=dd"}, 1).payload;
    const Result r = read(p);
    REQUIRE(r.tag.items.size() == 2);
    CHECK_FALSE(r.tag.damaged);
    REQUIRE(r.diagnostics.entries().size() == 1);
    CHECK(r.diagnostics.entries()[0].severity == Severity::Info);
    CHECK(r.diagnostics.entries()[0].position == kAt + p.size() - (4 + 4));   // the second field starts here
    CHECK(r.diagnostics.entries()[0].text.find("8 bytes") != std::string::npos);
}

TEST_CASE("Vorbis comment: bytes behind the last field are information", "[vorbis-comment]") {
    fb::Bytes p = fb::vorbis_comment("v", {"A=b"}).payload;
    p.push_back(std::byte{1});   // the framing bit of an Ogg comment header, which has no place in a FLAC block
    const Result r = read(p);
    REQUIRE(r.tag.items.size() == 2);
    CHECK_FALSE(r.tag.damaged);
    REQUIRE(r.diagnostics.entries().size() == 1);
    CHECK(r.diagnostics.entries()[0].severity == Severity::Info);
    CHECK(r.diagnostics.entries()[0].position == kAt + p.size() - 1);
    CHECK(r.tag.range.length == p.size());
}

TEST_CASE("Vorbis comment: the limit on the number of fields", "[vorbis-comment]") {
    Limits limits = Limits::defaults();
    limits.max_items_per_tag = 3;
    CHECK(read(fb::vorbis_comment("v", {"A=1", "B=2", "C=3"}).payload, limits).tag.items.size() == 4);
    try {
        (void)read(fb::vorbis_comment("v", {"A=1", "B=2", "C=3", "D=4"}).payload, limits);
        FAIL("no failure");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_LIMIT_EXCEEDED);
    }
    // the limit counts the fields that are there, not the count (D4 of M2.6g): 4 fields behind a huge count are refused at the limit 3, 3 are read
    try {
        (void)read(fb::vorbis_comment("v", {"A=1", "B=2", "C=3", "D=4"}, 0xFFFFFFFFu).payload, limits);
        FAIL("no failure");
    } catch (const Failure& f) {
        CHECK(f.status() == AG4_LIMIT_EXCEEDED);
    }
    const Result r = read(fb::vorbis_comment("v", {"A=1", "B=2", "C=3"}, 0xFFFFFFFFu).payload, limits);
    CHECK(r.tag.items.size() == 4);
    CHECK(r.tag.damaged);
}

TEST_CASE("Vorbis comment: a count far beyond the bytes is damage, not a limit (M2.6g D4)", "[vorbis-comment]") {
    // a count the bytes cannot hold, above the limit of the defaults (65536): the fields that are there are read, a warning; LimitExceeded before
    for (const uint32_t count : {100000u, 0xFFFFFFFFu, 65537u}) {
        const Result r = read(fb::vorbis_comment("v", {"A=b", "C=d"}, count).payload);
        REQUIRE(r.tag.items.size() == 3);
        CHECK(r.tag.items[2].texts == std::vector<std::string>{"d"});
        CHECK(r.tag.damaged);
        CHECK(has_diagnostic(r.diagnostics, Severity::Warning, "fewer fields than its count says"));
    }
    const Result e = read(fb::vorbis_comment("v", {}, 0xFFFFFFFFu).payload);
    REQUIRE(e.tag.items.size() == 1);   // the vendor
    CHECK(e.tag.damaged);
}

TEST_CASE("Vorbis comment: lengths are little endian", "[vorbis-comment]") {
    // vendor length 0x00000102 = 258 bytes: a big-endian reader would see 0x02010000
    const std::string vendor(258, 'x');
    const Result r = read(vendor, {"A=b"});
    REQUIRE(r.tag.items.size() == 2);
    CHECK(r.tag.items[0].texts.front().size() == 258);
    CHECK(r.tag.items[1].texts == std::vector<std::string>{"b"});
    const std::string longf = "T=" + std::string(298, 'y');   // length 300 = 0x012C
    const Result s = read("v", {longf});
    REQUIRE(s.tag.items.size() == 2);
    CHECK(s.tag.items[1].texts.front().size() == 298);
}

// ---- the channel mask (RFC 9639 8.6.2)

TEST_CASE("Channel mask: the examples of the RFC", "[vorbis-comment]") {
    CHECK(mask_of(kMask, "0x8") == 0x8u);
    CHECK(mask_of(kMask, "0x5003") == 0x5003u);
    CHECK(mask_of(kMask, "0x12104") == 0x12104u);
    CHECK(mask_of(kMask, "0x3") == 0x3u);
}

TEST_CASE("Channel mask: padded with zeros, any case of name and digits", "[vorbis-comment]") {
    CHECK(mask_of(kMask, "0X0003") == 0x3u);
    CHECK(mask_of(kMask, "0x0008") == 0x8u);
    CHECK(mask_of("waveformatextensible_channel_mask", "0x3f") == 0x3Fu);
    CHECK(mask_of("WaveFormatExtensible_Channel_Mask", "0X63F") == 0x63Fu);
    CHECK(mask_of(kMask, "0xAbCdEf") == 0xABCDEFu);
    CHECK(mask_of(kMask, "0xFFFFFFFF") == 0xFFFFFFFFu);
    CHECK(mask_of(kMask, "0x00000003") == 0x3u);
}

TEST_CASE("Channel mask: zero means no speaker positions", "[vorbis-comment]") {
    CHECK(mask_of(kMask, "0x0") == 0u);
    CHECK(mask_of(kMask, "0x00000000") == 0u);
}

TEST_CASE("Channel mask: malformed values give nullopt", "[vorbis-comment]") {
    CHECK_FALSE(mask_of(kMask, "3").has_value());
    CHECK_FALSE(mask_of(kMask, "").has_value());
    CHECK_FALSE(mask_of(kMask, "0x").has_value());
    CHECK_FALSE(mask_of(kMask, "0xG").has_value());
    CHECK_FALSE(mask_of(kMask, "0x3G").has_value());
    CHECK_FALSE(mask_of(kMask, "0x123456789").has_value());   // nine digits
    CHECK_FALSE(mask_of(kMask, "x3").has_value());
    CHECK_FALSE(mask_of(kMask, "00x3").has_value());
    CHECK_FALSE(mask_of(kMask, " 0x3").has_value());
    CHECK_FALSE(mask_of(kMask, "0x3 ").has_value());
    CHECK_FALSE(mask_of(kMask, "-0x3").has_value());
}

TEST_CASE("Channel mask: other names and no field", "[vorbis-comment]") {
    CHECK_FALSE(mask_of("CHANNEL_MASK", "0x3").has_value());
    CHECK_FALSE(mask_of("WAVEFORMATEXTENSIBLE_CHANNEL_MASK2", "0x3").has_value());
    CHECK_FALSE(vorbis_channel_mask(read("0x3", {}).tag).has_value());   // the vendor string is no field
    CHECK_FALSE(vorbis_channel_mask(TagInstance{}).has_value());
}

TEST_CASE("Channel mask: the first valid field of that name counts", "[vorbis-comment]") {
    const TagInstance both = read("v", {std::string(kMask) + "=0x3", std::string(kMask) + "=0x7"}).tag;
    CHECK(vorbis_channel_mask(both) == 0x3u);
    const TagInstance bad_first = read("v", {std::string(kMask) + "=zz", "TITLE=x", std::string(kMask) + "=0x7"}).tag;
    CHECK(vorbis_channel_mask(bad_first) == 0x7u);
}

// ---- deviation 4 (owner, 2026-10-11): pictures as base64 fields

namespace {

fb::Bytes image_bytes() {
    fb::Bytes b;
    for (int i = 0; i < 300; ++i) b.push_back(static_cast<std::byte>((i * 7 + 3) & 0xFF));   // every length mod 3 is covered by the tests below
    return b;
}

// The offset of the value of field `index` (0 = the first field) in the comment, for fields given to fb::vorbis_comment.
uint64_t value_offset(const std::string& vendor, const std::vector<std::string>& fields, size_t index) {
    uint64_t at = kAt + 4 + vendor.size() + 4;
    for (size_t i = 0; i < index; ++i) at += 4 + fields[i].size();
    return at + 4 + fields[index].find('=') + 1;
}

}  // namespace

TEST_CASE("Vorbis comment: METADATA_BLOCK_PICTURE is a picture", "[vorbis-comment]") {
    const fb::Bytes image = image_bytes();
    const fb::Bytes block = fb::picture(4, "image/png", "Back", 10, 20, 24, 0, image).payload;
    const std::string b64 = fb::base64(block);
    const std::vector<std::string> fields{"TITLE=T", "METADATA_BLOCK_PICTURE=" + b64};
    const Result r = read("v", fields);
    REQUIRE(r.tag.items.size() == 3);
    const Item& i = r.tag.items[2];
    CHECK(i.key == "METADATA_BLOCK_PICTURE");
    CHECK(i.kind == ItemKind::Picture);
    CHECK(i.raw.offset == value_offset("v", fields, 1) - 4 - 23);   // the item stays the field
    CHECK(i.raw.length == 4 + fields[1].size());
    CHECK(i.mime == "image/png");
    CHECK(i.description == "Back");
    CHECK(i.numbers == std::vector<uint64_t>{4, 10, 20, 24, 0});
    REQUIRE(i.payload);
    CHECK(i.payload->offset == value_offset("v", fields, 1));
    CHECK(i.payload->length == b64.size());
    CHECK(i.transform == kTransformBase64);
    CHECK(i.value_offset == block.size() - image.size());   // the image is the end of the PICTURE block
    CHECK(i.value_size == image.size());
    CHECK(i.texts.empty());
    REQUIRE(r.pictures.size() == 1);
    const PictureInfo& p = r.pictures[0];
    CHECK(p.item_index == 2);
    CHECK(p.type == PictureType::BackCover);
    CHECK(p.mime == "image/png");
    CHECK(p.description == "Back");
    CHECK(p.data.offset == i.payload->offset);
    CHECK(p.data.length == i.payload->length);
    CHECK(p.transform == kTransformBase64);
    CHECK(p.value_offset == i.value_offset);
    CHECK(p.size == image.size());
    CHECK_FALSE(p.linked);
    CHECK(has_diagnostic(r.diagnostics, Severity::Info, "METADATA_BLOCK_PICTURE"));
    CHECK_FALSE(has_diagnostic(r.diagnostics, Severity::Warning, ""));
}

TEST_CASE("Vorbis comment: COVERART with COVERARTMIME is a picture of type Other", "[vorbis-comment]") {
    for (size_t length : {300u, 299u, 298u, 1u}) {
        CAPTURE(length);
        fb::Bytes image = image_bytes();
        image.resize(length);
        const std::string b64 = fb::base64(image);
        // the names in any case; the MIME field may follow the picture
        const std::vector<std::string> fields{"coverart=" + b64, "CoverArtMime=image/jpeg"};
        const Result r = read("v", fields);
        REQUIRE(r.tag.items.size() == 3);
        const Item& i = r.tag.items[1];
        CHECK(i.kind == ItemKind::Picture);
        CHECK(i.key == "coverart");
        CHECK(i.mime == "image/jpeg");
        REQUIRE(i.payload);
        CHECK(i.payload->offset == value_offset("v", fields, 0));
        CHECK(i.payload->length == b64.size());
        CHECK(i.value_offset == 0);
        CHECK(i.value_size == length);
        CHECK(r.tag.items[2].kind == ItemKind::Text);   // the MIME field stays text
        REQUIRE(r.pictures.size() == 1);
        CHECK(r.pictures[0].type == PictureType::Other);   // Xiph wiki: "In the absence of other information the picture type 'Other'"
        CHECK(r.pictures[0].mime == "image/jpeg");
        CHECK(r.pictures[0].size == length);
        CHECK(r.pictures[0].item_index == 1);
        CHECK(has_diagnostic(r.diagnostics, Severity::Info, "COVERART"));
    }
}

TEST_CASE("Vorbis comment: several COVERART fields take the COVERARTMIME of their rank; pictures in field order", "[vorbis-comment]") {
    const std::string a = fb::base64(image_bytes()), b = fb::base64(fb::Bytes(5, std::byte{1}));
    const std::string block = fb::base64(fb::picture(3, "image/gif", "", 0, 0, 0, 0, fb::Bytes(4, std::byte{2})).payload);
    const Result r = read("v", {"COVERART=" + a, "METADATA_BLOCK_PICTURE=" + block, "COVERART=" + b, "COVERARTMIME=image/png"});
    REQUIRE(r.pictures.size() == 3);
    CHECK(r.pictures[0].item_index == 1);
    CHECK(r.pictures[0].mime == "image/png");
    CHECK(r.pictures[1].item_index == 2);
    CHECK(r.pictures[1].type == PictureType::FrontCover);
    CHECK(r.pictures[1].mime == "image/gif");
    CHECK(r.pictures[2].item_index == 3);
    CHECK(r.pictures[2].mime.empty());   // no second COVERARTMIME
    CHECK(r.pictures[2].size == 5);
}

TEST_CASE("Vorbis comment: a linked METADATA_BLOCK_PICTURE", "[vorbis-comment]") {
    const std::string url = "http://example.com/cover.png";
    fb::Bytes data;
    for (char c : url) data.push_back(static_cast<std::byte>(c));
    const Result r = read("v", {"METADATA_BLOCK_PICTURE=" + fb::base64(fb::picture(3, "-->", "", 0, 0, 0, 0, data).payload)});
    REQUIRE(r.pictures.size() == 1);
    CHECK(r.pictures[0].linked);
    CHECK(r.pictures[0].data.length == 0);
    CHECK(r.tag.items[1].kind == ItemKind::Picture);
    CHECK(r.tag.items[1].texts == std::vector<std::string>{url});
}

TEST_CASE("Vorbis comment: a picture field that is not base64 stays text, with a warning", "[vorbis-comment]") {
    const std::string good = fb::base64(fb::picture(3, "image/png", "", 0, 0, 0, 0, image_bytes()).payload);
    for (const std::string& value : {good.substr(0, good.size() - 1),                  // the padding cut
                                     good.substr(0, 40) + "\n" + good.substr(40),        // a line break
                                     std::string("not base64!"), std::string()}) {
        CAPTURE(value.size());
        for (const char* name : {"METADATA_BLOCK_PICTURE", "COVERART"}) {
            const Result r = read("v", {std::string(name) + "=" + value});
            REQUIRE(r.tag.items.size() == 2);
            CHECK(r.tag.items[1].kind == ItemKind::Text);
            CHECK(r.tag.items[1].texts == std::vector<std::string>{value});
            CHECK_FALSE(r.tag.items[1].payload);
            CHECK(r.pictures.empty());
            CHECK(has_diagnostic(r.diagnostics, Severity::Warning, "the field stays text"));
        }
    }
}

TEST_CASE("Vorbis comment: a METADATA_BLOCK_PICTURE whose PICTURE block cannot be read stays text", "[vorbis-comment]") {
    fb::Bytes block = fb::picture(3, "image/png", "", 0, 0, 0, 0, image_bytes()).payload;
    block.resize(block.size() - 1);   // the data length runs past the block
    const Result r = read("v", {"METADATA_BLOCK_PICTURE=" + fb::base64(block)});
    CHECK(r.tag.items[1].kind == ItemKind::Text);
    CHECK(r.pictures.empty());
    CHECK(has_diagnostic(r.diagnostics, Severity::Warning, "the decoded PICTURE block cannot be read"));
}

TEST_CASE("Vorbis comment: pictures in front of a damaged end are kept", "[vorbis-comment]") {
    const fb::Bytes payload =
        fb::vorbis_comment("v", {"COVERART=" + fb::base64(image_bytes())}, 2).payload;   // the count says 2 fields
    const Result r = read(payload);
    CHECK(r.tag.damaged);
    CHECK(r.pictures.size() == 1);
}
