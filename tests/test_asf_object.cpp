// SPDX-License-Identifier: LGPL-2.1-or-later
// The ASF objects against the specification (revision 01.20.03): the GUIDs, the walk over a run of objects (2.1), the Header Object (3.1), File
// Properties (3.2), Stream Properties with the WAVEFORMATEX (3.3, 9.1), Extended Stream Properties (4.1), the Header Extension Object (3.4) and the Data
// Object's fields (5.1).  Files come from the builder (tests/support/asf_builder.hpp, itself checked against the Python reference, ffprobe and mutagen) or are
// written by hand from the specification; expected values come from the specification and from the parameters given to the builder, never from the code
// under test.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "formats/asf_object.hpp"
#include "io/source.hpp"
#include "support/asf_builder.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace ab = testsupport::asfb;
using namespace ag4;

namespace {

Budget make_budget() { return Budget(Limits{}); }

std::span<const std::byte> span_of(const ab::Bytes& b, uint64_t at, uint64_t n) {
    return std::span<const std::byte>(b).subspan(static_cast<size_t>(at), static_cast<size_t>(n));
}

AsfObjectWalk walk_all(const ab::Bytes& bytes, uint32_t max_objects = 1000) {
    const ab::MemorySource src(bytes);
    Budget budget = make_budget();
    return walk_asf_objects(src, 0, bytes.size(), max_objects, budget);
}

// The object of a built file with the GUID `g`, searched in the header children.
const AsfObject* find(const std::vector<AsfObject>& objects, const AsfGuid& g) {
    for (const AsfObject& o : objects)
        if (o.guid == g) return &o;
    return nullptr;
}

AsfGuid to_array(const ab::Bytes& b) {
    AsfGuid g{};
    std::copy(b.begin(), b.end(), g.begin());
    return g;
}

}  // namespace

TEST_CASE("asf object: the GUID constants are the Windows GUIDs of the specification, the text round-trips") {
    static_assert(asf_id::kHeader[0] == std::byte{0x30} && asf_id::kHeader[15] == std::byte{0x6C});
    CHECK(asf_id::kHeader == to_array(ab::guid("75B22630-668E-11CF-A6D9-00AA0062CE6C")));
    CHECK(asf_guid_text(asf_id::kHeader) == "75B22630-668E-11CF-A6D9-00AA0062CE6C");
    CHECK(asf_guid_text(asf_id::kExtendedContentDescription) == "D2D0A440-E307-11D2-97F0-00A0C95EA850");
    CHECK(asf_guid_text(asf_id::kMetadataLibrary) == "44231C94-9498-49D1-A141-1D134E457054");
    CHECK(asf_guid_text(asf_id::kPadding) == "1806D474-CADF-4509-A4BA-9AABCB96AAE8");
    // every constant equals the builder's independent conversion of its text
    CHECK(asf_id::kData == to_array(ab::guid(ab::id::kData)));
    CHECK(asf_id::kFileProperties == to_array(ab::guid(ab::id::kFileProperties)));
    CHECK(asf_id::kStreamProperties == to_array(ab::guid(ab::id::kStreamProperties)));
    CHECK(asf_id::kHeaderExtension == to_array(ab::guid(ab::id::kHeaderExtension)));
    CHECK(asf_id::kContentDescription == to_array(ab::guid(ab::id::kContentDescription)));
    CHECK(asf_id::kMetadata == to_array(ab::guid(ab::id::kMetadata)));
    CHECK(asf_id::kAudioMedia == to_array(ab::guid(ab::id::kAudioMedia)));
    CHECK(asf_id::kReserved1 == to_array(ab::guid(ab::id::kReserved1)));
    CHECK(asf_id::kSimpleIndex == to_array(ab::guid(ab::id::kSimpleIndex)));
}

TEST_CASE("asf object: the walk lists the top-level objects of a file and the children of the header") {
    ab::FileSpec spec;
    const ab::Built b = ab::build(spec);
    const AsfObjectWalk top = walk_all(b.bytes);
    REQUIRE(top.objects.size() == 3);
    CHECK(top.complete);
    CHECK(top.objects[0].guid == asf_id::kHeader);
    CHECK(top.objects[0].range.offset == 0);
    CHECK(top.objects[0].range.length == b.header_size);
    CHECK(top.objects[1].guid == asf_id::kData);
    CHECK(top.objects[1].range.offset == b.data_offset);
    CHECK(top.objects[1].range.length == b.data_size);
    CHECK(top.objects[2].guid == asf_id::kSimpleIndex);
    CHECK(top.objects[2].range.end() == b.bytes.size());
    for (const AsfObject& o : top.objects) CHECK(o.payload.offset == o.range.offset + 24);

    const ab::MemorySource src(b.bytes);
    Budget budget = make_budget();
    const AsfObjectWalk kids = walk_asf_objects(src, 30, b.header_size, 100, budget);
    REQUIRE(kids.objects.size() >= 4);
    CHECK(kids.complete);
    CHECK(kids.objects[0].guid == asf_id::kFileProperties);
    CHECK(kids.objects[1].guid == asf_id::kStreamProperties);
    CHECK(kids.objects[2].guid == asf_id::kHeaderExtension);
    CHECK(kids.objects[3].guid == asf_id::kContentDescription);
    CHECK(kids.objects.back().range.end() == b.header_size);
}

TEST_CASE("asf object: an object whose size does not fit ends the walk and is listed with its problem") {
    ab::Bytes pad = ab::padding_object(16);   // 40 bytes
    SECTION("past the container") {
        ab::Bytes bytes = pad;
        const ab::Bytes second = ab::padding_object(100);
        bytes.insert(bytes.end(), second.begin(), second.end() - 50);   // 74 of 124 bytes
        const AsfObjectWalk w = walk_all(bytes);
        REQUIRE(w.objects.size() == 2);
        CHECK(!w.complete);
        CHECK(w.objects[0].problem == AsfProblem::None);
        CHECK(w.objects[1].problem == AsfProblem::PastParent);
        CHECK(w.objects[1].declared == 124);
        CHECK(w.objects[1].range.offset == 40);
        CHECK(w.objects[1].range.length == 74);   // clamped to the rest of the container
        CHECK(w.objects[1].payload.length == 50);
    }
    SECTION("one byte too long") {
        ab::Bytes bytes = pad;
        bytes[16] = std::byte{41};   // 40 bytes there
        const AsfObjectWalk w = walk_all(bytes);
        REQUIRE(w.objects.size() == 1);
        CHECK(w.objects[0].problem == AsfProblem::PastParent);
        CHECK(w.objects[0].range.length == 40);
    }
    SECTION("exactly the rest of the container") {
        const AsfObjectWalk w = walk_all(pad);
        REQUIRE(w.objects.size() == 1);
        CHECK(w.complete);
        CHECK(w.objects[0].problem == AsfProblem::None);
    }
    SECTION("a size below 24") {
        ab::Bytes bytes = pad;
        bytes[16] = std::byte{23};
        const AsfObjectWalk w = walk_all(bytes);
        REQUIRE(w.objects.size() == 1);
        CHECK(!w.complete);
        CHECK(w.objects[0].problem == AsfProblem::SizeTooSmall);
        CHECK(w.objects[0].declared == 23);
        CHECK(w.objects[0].range.length == 40);
    }
    SECTION("a size of 24 is an object without payload") {
        const ab::Bytes bytes = ab::object(ab::id::kPadding, {});
        const AsfObjectWalk w = walk_all(bytes);
        REQUIRE(w.objects.size() == 1);
        CHECK(w.complete);
        CHECK(w.objects[0].payload.length == 0);
    }
    SECTION("fewer than 24 trailing bytes") {
        ab::Bytes bytes = pad;
        bytes.insert(bytes.end(), 10, std::byte{0});
        const AsfObjectWalk w = walk_all(bytes);
        REQUIRE(w.objects.size() == 2);
        CHECK(!w.complete);
        CHECK(w.objects[1].problem == AsfProblem::TrailingBytes);
        CHECK(w.objects[1].range.offset == 40);
        CHECK(w.objects[1].range.length == 10);
        CHECK(w.objects[1].payload.length == 0);
        CHECK(w.objects[1].payload.offset == w.objects[1].range.end());   // an empty range inside the object, at its end
    }
    SECTION("a size of 2^64 - 1 does not overflow") {
        ab::Bytes bytes = pad;
        for (int i = 0; i < 8; ++i) bytes[16 + static_cast<size_t>(i)] = std::byte{0xFF};
        const AsfObjectWalk w = walk_all(bytes);
        REQUIRE(w.objects.size() == 1);
        CHECK(w.objects[0].problem == AsfProblem::PastParent);
        CHECK(w.objects[0].range.length == 40);
    }
    SECTION("an empty run") {
        const AsfObjectWalk w = walk_all({});
        CHECK(w.objects.empty());
        CHECK(w.complete);
    }
}

TEST_CASE("asf object: the walk is bounded by a count and by the memory budget") {
    ab::Bytes bytes;
    for (int i = 0; i < 10; ++i) {
        const ab::Bytes p = ab::padding_object(0);
        bytes.insert(bytes.end(), p.begin(), p.end());
    }
    CHECK(walk_all(bytes, 10).objects.size() == 10);
    try {
        walk_all(bytes, 9);
        FAIL("more objects than the limit must fail");
    } catch (const Failure& e) {
        CHECK(e.status() == AG4_LIMIT_EXCEEDED);
    }
    Limits tiny;
    tiny.max_memory_per_handle = 3 * 2 * sizeof(AsfObject);
    Budget budget(tiny);
    const ab::MemorySource src(bytes);
    try {
        walk_asf_objects(src, 0, bytes.size(), 100, budget);
        FAIL("the memory budget must be enforced");
    } catch (const Failure& e) {
        CHECK(e.status() == AG4_LIMIT_EXCEEDED);
    }
}

TEST_CASE("asf object: the Header Object") {
    ab::FileSpec spec;
    const ab::Built b = ab::build(spec);
    std::vector<std::string> problems;
    const auto h = parse_asf_header(span_of(b.bytes, 0, 30), &problems);
    REQUIRE(h);
    CHECK(h->size == b.header_size);
    CHECK(h->count == 4);   // File Properties, Stream Properties, Header Extension, Content Description (no Extended: it has no attributes)
    CHECK(h->reserved1 == 1);
    CHECK(h->reserved2 == 2);
    CHECK(problems.empty());

    ab::Bytes bad(b.bytes.begin(), b.bytes.begin() + 30);
    bad[29] = std::byte{3};
    problems.clear();
    CHECK(parse_asf_header(bad, &problems));
    REQUIRE(problems.size() == 1);
    CHECK(problems[0].find("reserved") != std::string::npos);

    bad[29] = std::byte{2};
    bad[16] = std::byte{29};
    bad[17] = std::byte{0};
    problems.clear();
    CHECK(parse_asf_header(bad, &problems));
    REQUIRE(problems.size() == 1);
    CHECK(problems[0].find("at least 30") != std::string::npos);

    ab::Bytes wrong = bad;
    wrong[0] = std::byte{0x31};   // not ASF_Header_Object
    CHECK(!parse_asf_header(wrong));
    CHECK(!parse_asf_header(span_of(b.bytes, 0, 29)));
}

TEST_CASE("asf object: File Properties") {
    ab::FileSpec spec;
    spec.preroll_ms = 3100;
    spec.packet_size = 3200;
    const ab::Built b = ab::build(spec);
    const AsfObjectWalk top = walk_all(b.bytes);
    const ab::MemorySource src(b.bytes);
    Budget budget = make_budget();
    const AsfObjectWalk kids = walk_asf_objects(src, 30, b.header_size, 100, budget);
    const AsfObject* fp = find(kids.objects, asf_id::kFileProperties);
    REQUIRE(fp);
    CHECK(fp->range.length == 104);
    std::vector<std::string> problems;
    const auto f = parse_asf_file_properties(span_of(b.bytes, fp->payload.offset, fp->payload.length), &problems);
    REQUIRE(f);
    CHECK(problems.empty());
    CHECK(f->file_id == to_array(ab::guid("0C9138E9-BD1B-4981-81C5-3AAB1D9F2E76")));
    CHECK(f->file_size == b.bytes.size());
    CHECK(f->packets == b.packet_count);
    CHECK(f->play_duration_100ns == (b.duration_ms + 3100ull) * 10000ull);
    CHECK(f->preroll_ms == 3100);
    CHECK(f->min_packet == 3200);
    CHECK(f->max_packet == 3200);
    CHECK(!f->broadcast());
    CHECK(f->seekable());
    CHECK(f->max_bitrate == spec.audio.avg_bytes_per_second * 8);
    (void)top;

    // the Broadcast flag and a reserved bit
    ab::Bytes p(b.bytes.begin() + static_cast<std::ptrdiff_t>(fp->payload.offset), b.bytes.begin() + static_cast<std::ptrdiff_t>(fp->payload.end()));
    p[64] = std::byte{0x09};   // flags 0x9: Broadcast and the reserved bit 3 (a real file of the library has this)
    problems.clear();
    const auto g = parse_asf_file_properties(p, &problems);
    REQUIRE(g);
    CHECK(g->broadcast());
    CHECK(!g->seekable());
    REQUIRE(problems.size() == 1);
    CHECK(problems[0].find("0x9") != std::string::npos);

    p[64] = std::byte{0x02};
    p[61] = std::byte{0x01};   // the preroll is a 64-bit value: 2^40 + 3100 ms
    const auto big = parse_asf_file_properties(p);
    REQUIRE(big);
    CHECK(big->preroll_ms == (1ull << 40) + 3100);
    p[61] = std::byte{0};
    p[72] = std::byte{0x01};   // maximum packet size differs from the minimum
    problems.clear();
    CHECK(parse_asf_file_properties(p, &problems));
    REQUIRE(problems.size() == 1);
    CHECK(problems[0].find("differs") != std::string::npos);

    CHECK(!parse_asf_file_properties(span_of(p, 0, 79)));
}

TEST_CASE("asf object: Stream Properties with a WAVEFORMATEX") {
    ab::FileSpec spec;
    spec.audio.format_tag = 0x0161;
    spec.audio.channels = 2;
    spec.audio.sample_rate = 44100;
    spec.audio.avg_bytes_per_second = 16000;
    spec.audio.block_align = 743;
    spec.audio.bits_per_sample = 16;
    spec.audio.stream = 3;
    const ab::Built b = ab::build(spec);
    const ab::MemorySource src(b.bytes);
    Budget budget = make_budget();
    const AsfObjectWalk kids = walk_asf_objects(src, 30, b.header_size, 100, budget);
    const AsfObject* sp = find(kids.objects, asf_id::kStreamProperties);
    REQUIRE(sp);
    std::vector<std::string> problems;
    const auto s = parse_asf_stream_properties(span_of(b.bytes, sp->payload.offset, sp->payload.length), &problems);
    REQUIRE(s);
    CHECK(problems.empty());
    CHECK(s->number == 3);
    CHECK(!s->encrypted);
    CHECK(s->kind == AsfStreamKind::Audio);
    CHECK(s->stream_type == asf_id::kAudioMedia);
    CHECK(s->error_correction == to_array(ab::guid(ab::id::kAudioSpread)));
    REQUIRE(s->audio);
    CHECK(s->audio->format_tag == 0x0161);
    CHECK(s->audio->channels == 2);
    CHECK(s->audio->sample_rate == 44100);
    CHECK(s->audio->avg_bytes_per_second == 16000);
    CHECK(s->audio->block_align == 743);
    CHECK(s->audio->bits_per_sample == 16);
    CHECK(s->audio->extra_size == 10);   // the WMA tail: DWORD, WORD, DWORD
    CHECK(s->audio->extra_available == 10);
    // the error correction data of ASF_Audio_Spread follow the type-specific data (3.3): the object is 24 + 54 + 28 + 8 bytes
    CHECK(sp->range.length == 24 + 54 + (18 + 10) + 8);
    CHECK(s->type_specific_size == 28);

    // the flag bits: stream number 0..6, bit 15 encrypted
    ab::Bytes p(b.bytes.begin() + static_cast<std::ptrdiff_t>(sp->payload.offset), b.bytes.begin() + static_cast<std::ptrdiff_t>(sp->payload.end()));
    p[48] = std::byte{0xFF};   // bit 7 is reserved: the stream number is bits 0 to 6
    p[49] = std::byte{0x80};
    const auto e = parse_asf_stream_properties(p);
    REQUIRE(e);
    CHECK(e->number == 127);
    CHECK(e->encrypted);

    // stream number 0 is invalid but kept
    p[48] = std::byte{0};
    p[49] = std::byte{0};
    problems.clear();
    const auto z = parse_asf_stream_properties(p, &problems);
    REQUIRE(z);
    CHECK(z->number == 0);
    REQUIRE(problems.size() == 1);
    CHECK(problems[0].find("stream number 0") != std::string::npos);

    // a type-specific data length that does not fit the object
    ab::Bytes q(p);
    q[40] = std::byte{0xFF};
    q[41] = std::byte{0xFF};
    CHECK(!parse_asf_stream_properties(q));
    CHECK(!parse_asf_stream_properties(span_of(p, 0, 53)));
}

TEST_CASE("asf object: an audio stream with short or inconsistent type-specific data") {
    const auto make = [](size_t type_specific, uint16_t cb_size) {
        ab::Bytes p = ab::guid(ab::id::kAudioMedia);
        const ab::Bytes none = ab::guid(ab::id::kNoErrorCorrection);
        p.insert(p.end(), none.begin(), none.end());
        for (int i = 0; i < 8; ++i) p.push_back(std::byte{0});   // time offset
        auto put32 = [&](uint32_t v) {
            for (int i = 0; i < 4; ++i) p.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
        };
        put32(static_cast<uint32_t>(type_specific));
        put32(0);
        p.push_back(std::byte{1});
        p.push_back(std::byte{0});
        put32(0);
        for (size_t i = 0; i < type_specific; ++i) p.push_back(std::byte{0});
        if (type_specific >= 18) {
            p[54 + 16] = static_cast<std::byte>(cb_size & 0xFF);
            p[54 + 17] = static_cast<std::byte>(cb_size >> 8);
        }
        return p;
    };
    std::vector<std::string> problems;
    auto s = parse_asf_stream_properties(make(10, 0), &problems);   // too short for a WAVEFORMATEX
    REQUIRE(s);
    CHECK(!s->audio);
    CHECK(problems.size() == 1);

    problems.clear();
    s = parse_asf_stream_properties(make(16, 0), &problems);   // the 16-byte form without cbSize
    REQUIRE(s);
    REQUIRE(s->audio);
    CHECK(s->audio->extra_size == 0);
    REQUIRE(problems.size() == 1);
    CHECK(problems[0].find("cbSize") != std::string::npos);

    problems.clear();
    s = parse_asf_stream_properties(make(18 + 4, 9), &problems);   // cbSize says 9, four bytes are there
    REQUIRE(s);
    REQUIRE(s->audio);
    CHECK(s->audio->extra_size == 9);
    CHECK(s->audio->extra_available == 4);
    REQUIRE(problems.size() == 1);

    problems.clear();
    s = parse_asf_stream_properties(make(18, 0), &problems);   // a plain PCM-style WAVEFORMATEX
    REQUIRE(s);
    CHECK(problems.empty());
}

TEST_CASE("asf object: a video stream is not given an audio format") {
    ab::Bytes p = ab::guid(ab::id::kVideoMedia);
    const ab::Bytes none = ab::guid(ab::id::kNoErrorCorrection);
    p.insert(p.end(), none.begin(), none.end());
    p.insert(p.end(), 8, std::byte{0});
    for (const uint32_t v : {51u, 0u}) {
        for (int i = 0; i < 4; ++i) p.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
    }
    p.push_back(std::byte{2});
    p.push_back(std::byte{0});
    p.insert(p.end(), 4 + 51, std::byte{0});
    const auto s = parse_asf_stream_properties(p);
    REQUIRE(s);
    CHECK(s->kind == AsfStreamKind::Video);
    CHECK(!s->audio);
    CHECK(s->number == 2);
}

TEST_CASE("asf object: Extended Stream Properties with names, extension systems and an embedded Stream Properties Object") {
    // 64 fixed bytes: start, end, seven DWORDs, flags, stream number, language index, average time per frame, the two counts
    ab::Bytes p;
    auto put = [&](uint64_t v, int n) {
        for (int i = 0; i < n; ++i) p.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
    };
    put(1000, 8);      // start time
    put(61000, 8);     // end time
    put(128000, 4);    // data bitrate
    for (int i = 0; i < 6; ++i) put(0, 4);
    put(0, 4);         // flags
    put(7, 2);         // stream number
    put(0, 2);         // language ID index
    put(0, 8);         // average time per frame
    put(2, 2);         // two stream names
    put(1, 2);         // one payload extension system
    for (const char* name : {"A", "BC"}) {
        const ab::Bytes w = ab::wstr(name);
        put(0, 2);
        put(w.size(), 2);
        p.insert(p.end(), w.begin(), w.end());
    }
    const ab::Bytes system = ab::guid("399595EC-8667-4E2D-8FDB-98814CE76C1E");   // ASF_Payload_Extension_System_Timecode
    p.insert(p.end(), system.begin(), system.end());
    put(0xFFFF, 2);
    put(3, 4);
    p.insert(p.end(), 3, std::byte{9});
    const size_t embedded_at = p.size();
    ab::FileSpec spec;
    spec.audio.stream = 7;
    const ab::Built b = ab::build(spec);
    const ab::MemorySource src(b.bytes);
    Budget budget = make_budget();
    const AsfObject* sp = nullptr;
    const AsfObjectWalk kids = walk_asf_objects(src, 30, b.header_size, 100, budget);
    sp = find(kids.objects, asf_id::kStreamProperties);
    REQUIRE(sp);
    p.insert(p.end(), b.bytes.begin() + static_cast<std::ptrdiff_t>(sp->range.offset), b.bytes.begin() + static_cast<std::ptrdiff_t>(sp->range.end()));

    std::vector<std::string> problems;
    const auto e = parse_asf_extended_stream(p, &problems);
    REQUIRE(e);
    CHECK(problems.empty());
    CHECK(e->number == 7);
    CHECK(e->start_ms == 1000);
    CHECK(e->end_ms == 61000);
    CHECK(e->data_bitrate == 128000);
    CHECK(e->embedded.offset == embedded_at);
    CHECK(e->embedded.length == sp->range.length);

    // the embedded object parses as a Stream Properties Object
    const auto inner = parse_asf_stream_properties(span_of(p, e->embedded.offset + 24, e->embedded.length - 24));
    REQUIRE(inner);
    CHECK(inner->number == 7);

    // without the embedded object
    const auto bare = parse_asf_extended_stream(span_of(p, 0, embedded_at), &problems);
    REQUIRE(bare);
    CHECK(bare->embedded.length == 0);

    // a name that does not fit, and a short payload
    CHECK(!parse_asf_extended_stream(span_of(p, 0, 70)));
    CHECK(!parse_asf_extended_stream(span_of(p, 0, 63)));

    // an embedded object whose size does not fit is reported and left out
    ab::Bytes cut(p.begin(), p.end() - 5);
    problems.clear();
    const auto c = parse_asf_extended_stream(cut, &problems);
    REQUIRE(c);
    CHECK(c->embedded.length == 0);
    CHECK(problems.size() == 1);
}

TEST_CASE("asf object: the Header Extension Object") {
    ab::FileSpec spec;
    spec.languages = {"en-US"};
    spec.metadata = {ab::dword_attr("X", 1)};
    const ab::Built b = ab::build(spec);
    const ab::MemorySource src(b.bytes);
    Budget budget = make_budget();
    const AsfObjectWalk kids = walk_asf_objects(src, 30, b.header_size, 100, budget);
    const AsfObject* he = find(kids.objects, asf_id::kHeaderExtension);
    REQUIRE(he);
    std::vector<std::string> problems;
    const auto h = parse_asf_header_extension(span_of(b.bytes, he->payload.offset, he->payload.length), &problems);
    REQUIRE(h);
    CHECK(problems.empty());
    CHECK(h->data_size == he->range.length - 46);
    CHECK(h->data.offset == 22);
    CHECK(h->data.length == h->data_size);
    // the children walk over the data
    const uint64_t at = he->payload.offset + h->data.offset;
    Budget budget2 = make_budget();
    const AsfObjectWalk inner = walk_asf_objects(src, at, at + h->data.length, 100, budget2);
    REQUIRE(inner.objects.size() == 2);
    CHECK(inner.complete);
    CHECK(inner.objects[0].guid == asf_id::kLanguageList);
    CHECK(inner.objects[1].guid == asf_id::kMetadata);

    ab::Bytes p(b.bytes.begin() + static_cast<std::ptrdiff_t>(he->payload.offset), b.bytes.begin() + static_cast<std::ptrdiff_t>(he->payload.end()));
    ab::Bytes bad = p;
    bad[0] = std::byte{0};   // the reserved GUID
    problems.clear();
    CHECK(parse_asf_header_extension(bad, &problems));
    REQUIRE(problems.size() == 1);
    CHECK(problems[0].find("ASF_Reserved_1") != std::string::npos);

    bad = p;
    bad[16] = std::byte{7};   // reserved field 2
    problems.clear();
    CHECK(parse_asf_header_extension(bad, &problems));
    REQUIRE(problems.size() == 1);
    CHECK(problems[0].find("6 expected") != std::string::npos);

    bad = p;
    bad[18] = std::byte{0xFF};   // a data size past the object: clamped to the payload
    bad[19] = std::byte{0xFF};
    bad[20] = std::byte{0xFF};
    bad[21] = std::byte{0x7F};
    problems.clear();
    const auto g = parse_asf_header_extension(bad, &problems);
    REQUIRE(g);
    CHECK(g->data.length == p.size() - 22);
    CHECK(problems.size() == 1);

    CHECK(!parse_asf_header_extension(span_of(p, 0, 21)));

    // from the 22 fixed bytes and the size of the payload, as the reader reads it
    problems.clear();
    const auto f = parse_asf_header_extension(span_of(p, 0, 22), p.size(), &problems);
    REQUIRE(f);
    CHECK(problems.empty());
    CHECK(f->data_size == h->data_size);
    CHECK(f->data.offset == 22);
    CHECK(f->data.length == h->data.length);
    CHECK(!parse_asf_header_extension(span_of(p, 0, 22), 21));
    CHECK(!parse_asf_header_extension(span_of(p, 0, 21), p.size()));
}

TEST_CASE("asf object: the Data Object's fields") {
    ab::FileSpec spec;
    const ab::Built b = ab::build(spec);
    std::vector<std::string> problems;
    const auto d = parse_asf_data_header(span_of(b.bytes, b.data_offset + 24, 26), &problems);
    REQUIRE(d);
    CHECK(problems.empty());
    CHECK(d->file_id == to_array(ab::guid("0C9138E9-BD1B-4981-81C5-3AAB1D9F2E76")));
    CHECK(d->total_packets == b.packet_count);
    CHECK(d->reserved == 0x0101);

    ab::Bytes p(b.bytes.begin() + static_cast<std::ptrdiff_t>(b.data_offset + 24), b.bytes.begin() + static_cast<std::ptrdiff_t>(b.data_offset + 50));
    p[24] = std::byte{0};
    problems.clear();
    CHECK(parse_asf_data_header(p, &problems));
    CHECK(problems.size() == 1);
    CHECK(!parse_asf_data_header(span_of(p, 0, 25)));
    CHECK(kAsfDataHeader == 50);
}
