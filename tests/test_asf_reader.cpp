// SPDX-License-Identifier: LGPL-2.1-or-later
// The ASF reader on files of the builder (tests/support/asf_builder.hpp, written from the ASF specification revision 01.20.03 and checked against the Python
// reference, ffprobe, FFmpeg and mutagen).  Every expected value comes from the parameters the builder was given or from the specification, never from the
// reader.  Every model is checked for a consistent layout that covers every byte, consistent tags and valid ranges.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "formats/asf_object.hpp"
#include "formats/asf_reader.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "support/asf_builder.hpp"
#include "support/id3v2_builder.hpp"
#include "support/mpeg_builder.hpp"
#include "tags/fields.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ab = testsupport::asfb;
namespace ib = id3v2_builder;
namespace mb = testsupport::mpegb;
using ag4::ChannelMode;
using ag4::Codec;
using ag4::Container;
using ag4::FileModel;
using ag4::LayoutNode;
using ag4::Severity;
using ag4::TagType;
using ag4::Understanding;

namespace {

void check_model(const FileModel& m, uint64_t size) {
    CHECK(ag4::layout_is_consistent(m.layout, size));
    CHECK(ag4::layout_covered_bytes(m.layout) == size);
    CHECK(ag4::tags_consistent(m, size));
    CHECK(ag4::ranges_valid(m.audio_ranges, size));
}

FileModel read(const ab::Bytes& b, const ag4::ReaderOptions& o = {}) {
    const ab::MemorySource s(b);
    FileModel m = ag4::read_asf(s, o);
    check_model(m, b.size());
    return m;
}

int status_of(const ab::Bytes& b, const ag4::ReaderOptions& o = {}) {
    try {
        read(b, o);
    } catch (const ag4::Failure& e) {
        return e.status();
    }
    return 0;
}

bool has(const FileModel& m, Severity s, std::string_view text) {
    for (const ag4::Diagnostic& d : m.diagnostics.entries())
        if (d.severity == s && d.text.find(text) != std::string::npos) return true;
    return false;
}

size_t warnings(const FileModel& m) {
    size_t n = 0;
    for (const ag4::Diagnostic& d : m.diagnostics.entries())
        if (d.severity == Severity::Warning) ++n;
    return n;
}

std::vector<std::string> names(const LayoutNode& n) {
    std::vector<std::string> r;
    for (const LayoutNode& c : n.children) r.push_back(c.name);
    return r;
}

const LayoutNode* child(const LayoutNode& n, std::string_view name, size_t which = 0) {
    for (const LayoutNode& c : n.children)
        if (c.name == name && which-- == 0) return &c;
    return nullptr;
}

void put_at(ab::Bytes& b, uint64_t at, uint64_t v, int n) {
    for (int i = 0; i < n; ++i) b[static_cast<size_t>(at) + static_cast<size_t>(i)] = static_cast<std::byte>((v >> (8 * i)) & 0xFF);
}

std::vector<const ag4::TagInstance*> tags_of(const FileModel& m, TagType type) {
    std::vector<const ag4::TagInstance*> r;
    for (const ag4::TagInstance& t : m.tags)
        if (t.type == type) r.push_back(&t);
    return r;
}

std::vector<std::string> field(const FileModel& m, ag4::Field f) { return ag4::field_values(m, f); }

ab::Bytes bytes_of(std::initializer_list<int> v) {
    ab::Bytes b;
    for (int x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}

const ab::Bytes kPng = bytes_of({0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 1, 2, 3});

// File Properties starts at 30; its payload (File ID, file size, creation, packets, play, send, preroll, flags, sizes, bitrate) 24 bytes in.
constexpr uint64_t kFp = 30 + 24;

}  // namespace

TEST_CASE("asf reader: a plain WMA file") {
    ab::FileSpec spec;
    const ab::Built b = ab::build(spec);
    const FileModel m = read(b.bytes);
    CHECK(m.format.container == Container::Asf);
    CHECK(m.format.codec == Codec::Wma);
    CHECK(m.format.raw_codec_id == 0x0161);
    CHECK(m.format.confidence == 100);
    const ag4::AudioProperties& a = m.audio;
    CHECK(a.sample_rate == 44100);
    CHECK(a.channels == 2);
    CHECK(a.mode == ChannelMode::Stereo);
    CHECK(a.bits_per_sample == 0);   // a coded format
    CHECK(a.bitrate_nominal == 128000);   // nAvgBytesPerSec 16000 x 8
    CHECK(a.vbr);
    CHECK(a.encoder_delay == 0);
    CHECK(a.encoder_padding == 0);
    // 40 objects of 30 ms: 1.2 s = 52,920 samples at 44,100 Hz, not exact (the play duration is the only source)
    CHECK(a.samples == 52920);
    CHECK(!a.samples_exact);
    // the average bit rate: the packets over the duration
    CHECK(a.bitrate_average == (b.data_size - 50) * 8 * 44100 / 52920);
    // the audio range is the Data Object behind its 50 header bytes, exact
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.exact);
    CHECK(!m.audio_ranges.in_sample_order);
    CHECK(m.audio_ranges.ranges[0].offset == b.data_offset + 50);
    CHECK(m.audio_ranges.ranges[0].length == b.data_size - 50);
    CHECK(m.audio_ranges.limit == b.data_offset + b.data_size);
    // the layout: the header, the data, the index
    CHECK(names(m.layout) == std::vector<std::string>{"Header Object", "Data Object", "Simple Index Object"});
    CHECK(m.layout.children[0].range.length == b.header_size);
    const LayoutNode& data = m.layout.children[1];
    CHECK(names(data) == std::vector<std::string>{"header", "packets"});
    CHECK(data.children[0].range.length == 50);
    CHECK(data.children[1].range.offset == b.data_offset + 50);
    CHECK(data.children[1].range.length == b.data_size - 50);
    CHECK(names(m.layout.children[0]) == std::vector<std::string>{"header", "File Properties", "Stream Properties", "Header Extension", "Content Description"});
    CHECK(warnings(m) == 0);
    CHECK(m.diagnostics.entries().empty());
}

TEST_CASE("asf reader: the audio format of the stream") {
    const auto read_with = [](uint16_t tag, uint16_t channels, uint32_t rate, uint16_t bits) {
        ab::FileSpec s;
        s.audio.format_tag = tag;
        s.audio.channels = channels;
        s.audio.sample_rate = rate;
        s.audio.bits_per_sample = bits;
        return read(ab::build(s).bytes);
    };
    const FileModel v1 = read_with(0x0160, 1, 22050, 16);
    CHECK(v1.format.codec == Codec::Wma);
    CHECK(v1.format.raw_codec_id == 0x0160);
    CHECK(v1.audio.mode == ChannelMode::Mono);
    CHECK(v1.audio.channels == 1);
    CHECK(v1.audio.sample_rate == 22050);
    CHECK(read_with(0x0162, 6, 48000, 24).format.codec == Codec::WmaPro);
    const FileModel pro = read_with(0x0162, 6, 48000, 24);
    CHECK(pro.audio.mode == ChannelMode::Multichannel);
    CHECK(pro.audio.channels == 6);
    CHECK(pro.audio.bits_per_sample == 0);
    const FileModel lossless = read_with(0x0163, 2, 96000, 24);
    CHECK(lossless.format.codec == Codec::WmaLossless);
    CHECK(lossless.audio.bits_per_sample == 24);   // the lossless codec has a sample depth
    const FileModel other = read_with(0x7A21, 1, 8000, 16);
    CHECK(other.format.codec == Codec::Other);
    CHECK(other.format.raw_codec_id == 0x7A21);
    CHECK(other.audio.bits_per_sample == 0);
    const FileModel three = read_with(0x0161, 3, 44100, 16);
    CHECK(three.audio.mode == ChannelMode::Multichannel);
}

TEST_CASE("asf reader: the duration is the play duration minus the preroll") {
    ab::FileSpec spec;
    const ab::Built b = ab::build(spec);
    SECTION("rounded down") {
        ab::Bytes f = b.bytes;
        put_at(f, kFp + 40, 3100ull * 10000 + 10000001, 8);   // play duration: preroll + 1.0000001 s
        const FileModel m = read(f);
        CHECK(m.audio.samples == 44100);
        put_at(f, kFp + 40, 3100ull * 10000 + 5000000, 8);   // 0.5 s
        CHECK(read(f).audio.samples == 22050);
        put_at(f, kFp + 40, 3100ull * 10000 + 3, 8);   // a few hundred nanoseconds: less than one sample
        CHECK(read(f).audio.samples == 0);
    }
    SECTION("the preroll is in milliseconds") {
        ab::Bytes f = b.bytes;
        put_at(f, kFp + 56, 0, 8);   // no preroll: the whole play duration counts
        const FileModel m = read(f);
        CHECK(m.audio.samples == (b.duration_ms + 3100ull) * 44100 / 1000);
    }
    SECTION("the Broadcast flag, a play duration of 0, a preroll that is not below it") {
        ab::Bytes f = b.bytes;
        put_at(f, kFp + 64, 3, 4);   // Broadcast and Seekable
        FileModel m = read(f);
        CHECK(m.audio.samples == 0);
        CHECK(has(m, Severity::Warning, "Broadcast flag"));
        f = b.bytes;
        put_at(f, kFp + 40, 0, 8);
        m = read(f);
        CHECK(m.audio.samples == 0);
        CHECK(has(m, Severity::Warning, "play duration is 0"));
        f = b.bytes;
        put_at(f, kFp + 40, 3100ull * 10000, 8);   // equal to the preroll
        m = read(f);
        CHECK(m.audio.samples == 0);
        CHECK(has(m, Severity::Warning, "preroll"));
        f = b.bytes;
        put_at(f, kFp + 56, 0xFFFFFFFFFFFFFFFFull, 8);   // a preroll whose product with 10,000 overflows
        m = read(f);
        CHECK(m.audio.samples == 0);
        CHECK(has(m, Severity::Warning, "preroll"));
    }
    SECTION("a play duration whose sample count does not fit") {
        ab::Bytes f = b.bytes;
        put_at(f, kFp + 40, 0xFFFFFFFFFFFFFFFFull, 8);
        put_at(f, kFp + 56, 0, 8);
        const FileModel m = read(f);   // 1.8e12 s x 44,100 Hz = 8.1e16: fits in 64 bits
        CHECK(m.audio.samples == 0xFFFFFFFFFFFFFFFFull / 10000000 * 44100 + (0xFFFFFFFFFFFFFFFFull % 10000000) * 44100 / 10000000);
        ab::FileSpec fast;
        fast.audio.sample_rate = 0xFFFFFFFFu;
        ab::Bytes g = ab::build(fast).bytes;
        put_at(g, kFp + 40, 0xFFFFFFFFFFFFFFFFull, 8);
        put_at(g, kFp + 56, 0, 8);
        const FileModel n = read(g);   // 1.8e12 s x 4.3e9 Hz overflows
        CHECK(n.audio.samples == 0);
        CHECK(has(n, Severity::Warning, "does not fit"));
    }
}

TEST_CASE("asf reader: the audio stream is the first audio stream with a WAVEFORMATEX, wherever it stands") {
    SECTION("a video stream in front of it") {
        ab::FileSpec video;
        video.audio.stream = 1;
        const ab::Built vb = ab::build(video);
        // a Stream Properties Object for a video stream with 51 bytes of type-specific data, inserted in front of the audio stream's
        ab::Bytes sp = ab::guid(ab::id::kVideoMedia);
        const ab::Bytes none = ab::guid(ab::id::kNoErrorCorrection);
        sp.insert(sp.end(), none.begin(), none.end());
        sp.insert(sp.end(), 8, std::byte{0});
        for (const uint32_t v : {51u, 0u})
            for (int i = 0; i < 4; ++i) sp.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
        sp.push_back(std::byte{1});
        sp.push_back(std::byte{0});
        sp.insert(sp.end(), 4 + 51, std::byte{0});
        ab::FileSpec spec;
        spec.audio.stream = 2;
        spec.header_children = {ab::object(ab::id::kStreamProperties, sp)};
        const FileModel m = read(ab::build(spec).bytes);
        CHECK(m.format.codec == Codec::Wma);
        CHECK(m.audio.sample_rate == 44100);
        (void)vb;
    }
    SECTION("two audio streams: the first counts, with an information") {
        ab::FileSpec first;
        first.audio.stream = 1;
        first.audio.channels = 1;
        first.audio.sample_rate = 8000;
        const ab::Built f = ab::build(first);
        // the second audio stream: the Stream Properties Object of another build
        ab::FileSpec second;
        second.audio.stream = 2;
        second.audio.channels = 2;
        second.audio.sample_rate = 48000;
        const ab::Built s = ab::build(second);
        const ag4::AsfObjectWalk wf = [&] {
            const ab::MemorySource src(s.bytes);
            ag4::Budget budget{ag4::Limits{}};
            return ag4::walk_asf_objects(src, 30, s.header_size, 100, budget);
        }();
        ab::Bytes extra_object(s.bytes.begin() + static_cast<std::ptrdiff_t>(wf.objects[1].range.offset),
                               s.bytes.begin() + static_cast<std::ptrdiff_t>(wf.objects[1].range.end()));
        ab::FileSpec spec = first;
        spec.header_children = {extra_object};
        const FileModel m = read(ab::build(spec).bytes);
        CHECK(m.audio.sample_rate == 8000);
        CHECK(m.audio.channels == 1);
        CHECK(has(m, Severity::Info, "2 audio streams"));
        (void)f;
    }
    SECTION("an audio stream inside an Extended Stream Properties Object") {
        // no free-standing audio stream: the only one is embedded in the extension
        ab::FileSpec donor;
        donor.audio.stream = 5;
        donor.audio.sample_rate = 32000;
        const ab::Built d = ab::build(donor);
        const ab::MemorySource src(d.bytes);
        ag4::Budget budget{ag4::Limits{}};
        const ag4::AsfObjectWalk w = ag4::walk_asf_objects(src, 30, d.header_size, 100, budget);
        const ab::Bytes inner(d.bytes.begin() + static_cast<std::ptrdiff_t>(w.objects[1].range.offset),
                              d.bytes.begin() + static_cast<std::ptrdiff_t>(w.objects[1].range.end()));
        ab::Bytes payload;
        auto put = [&](uint64_t v, int n) {
            for (int i = 0; i < n; ++i) payload.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
        };
        put(0, 8);
        put(0, 8);
        put(128000, 4);
        for (int i = 0; i < 6; ++i) put(0, 4);
        put(0, 4);
        put(5, 2);
        put(0, 2);
        put(0, 8);
        put(0, 2);
        put(0, 2);
        payload.insert(payload.end(), inner.begin(), inner.end());
        ab::FileSpec spec;
        spec.extension_children = {ab::object("14E6A5CB-C672-4332-8399-A96952065B5A", payload)};
        // the free-standing audio stream of the spec is replaced by dropping it from the file: build, then cut the object out
        ab::Built b = ab::build(spec);
        const FileModel with_both = read(b.bytes);
        CHECK(with_both.audio.sample_rate == 44100);   // the free-standing stream comes first in the file
        // the embedded stream alone: turn the free-standing Stream Properties Object into an unknown object by changing its GUID
        const ab::MemorySource src2(b.bytes);
        ag4::Budget budget2{ag4::Limits{}};
        const ag4::AsfObjectWalk w2 = ag4::walk_asf_objects(src2, 30, b.header_size, 100, budget2);
        ab::Bytes patched = b.bytes;
        patched[static_cast<size_t>(w2.objects[1].range.offset)] = std::byte{0x00};
        const FileModel only_embedded = read(patched);
        CHECK(only_embedded.audio.sample_rate == 32000);
        CHECK(only_embedded.format.codec == Codec::Wma);
    }
    SECTION("no audio stream") {
        ab::FileSpec spec;
        ab::Built b = ab::build(spec);
        const ab::MemorySource src(b.bytes);
        ag4::Budget budget{ag4::Limits{}};
        const ag4::AsfObjectWalk w = ag4::walk_asf_objects(src, 30, b.header_size, 100, budget);
        ab::Bytes patched = b.bytes;
        patched[static_cast<size_t>(w.objects[1].range.offset)] = std::byte{0x00};   // the Stream Properties Object is now unknown
        const FileModel m = read(patched);
        CHECK(m.format.codec == Codec::Unknown);
        CHECK(m.audio.sample_rate == 0);
        CHECK(m.audio.samples == 0);
        CHECK(has(m, Severity::Warning, "no Stream Properties"));
        CHECK(has(m, Severity::Warning, "no stream to take"));
        CHECK(m.format.container == Container::Asf);
    }
}

TEST_CASE("asf reader: the attribute objects are four kinds of tag, in file order") {
    ab::FileSpec spec;
    spec.title = "Title";
    spec.author = "Artist";
    spec.extended = {ab::string_attr("WM/AlbumTitle", "Album"), ab::bool_attr("WM/IsCompilation", true)};
    spec.languages = {"en-US", "fr-FR"};
    spec.metadata = {ab::dword_attr("IsVBR", 1)};
    ab::Attr lib = ab::string_attr("WM/Composer", "Composer");
    lib.language = 1;
    spec.library = {lib};
    const ab::Built b = ab::build(spec);
    const FileModel m = read(b.bytes);
    // the file order: the builder writes the Header Extension Object (with the Metadata and Metadata Library Objects) in front of the Content Description
    // Object and the Extended Content Description Object
    REQUIRE(m.tags.size() == 4);
    CHECK(m.tags[0].type == TagType::AsfMetadata);
    CHECK(m.tags[1].type == TagType::AsfMetadataLibrary);
    CHECK(m.tags[2].type == TagType::AsfContent);
    CHECK(m.tags[3].type == TagType::AsfExtended);
    for (size_t i = 1; i < m.tags.size(); ++i) CHECK(m.tags[i].range.offset >= m.tags[i - 1].range.end());
    for (const ag4::TagInstance& t : m.tags) {
        CHECK(t.position == ag4::TagPosition::Inside);
        CHECK(!t.damaged);
        CHECK(t.id != 0);
    }
    CHECK(m.tags[0].items.size() == 1);   // IsVBR
    CHECK(m.tags[2].items.size() == 2);   // Title and Author
    CHECK(m.tags[3].items.size() == 2);
    CHECK(m.tags[1].items[0].language == "fr-FR");
    // the layout: each attribute object has its items as children
    const LayoutNode& header = m.layout.children[0];
    const LayoutNode* content = child(header, "Content Description");
    REQUIRE(content);
    CHECK(names(*content) == std::vector<std::string>{"header", "Title", "Author"});
    const LayoutNode* extension = child(header, "Header Extension");
    REQUIRE(extension);
    CHECK(names(*extension) == std::vector<std::string>{"header", "Language List", "Metadata", "Metadata Library"});
    const LayoutNode* meta = child(*extension, "Metadata");
    REQUIRE(meta);
    CHECK(names(*meta) == std::vector<std::string>{"header", "IsVBR"});
    // the tag instance's range is its object
    CHECK(m.tags[0].range.offset == meta->range.offset);
    CHECK(m.tags[0].range.length == meta->range.length);
    CHECK(warnings(m) == 0);
}

TEST_CASE("asf reader: pictures of the attribute objects") {
    ab::FileSpec spec;
    spec.extended = {ab::bytes_attr("WM/Picture", ab::picture_value(3, "image/png", "Front", kPng))};
    spec.library = {ab::bytes_attr("WM/Picture", ab::picture_value(4, "image/jpeg", "", kPng))};
    const FileModel m = read(ab::build(spec).bytes);
    // in file order: the Library Object (inside the Header Extension Object) comes before the Extended Content Description Object
    REQUIRE(m.pictures.size() == 2);
    CHECK(m.pictures[0].type == ag4::PictureType::BackCover);
    CHECK(m.pictures[0].mime == "image/jpeg");
    CHECK(m.pictures[1].type == ag4::PictureType::FrontCover);
    CHECK(m.pictures[1].mime == "image/png");
    CHECK(m.pictures[1].description == "Front");
    CHECK(m.pictures[1].size == kPng.size());
    for (const ag4::PictureInfo& p : m.pictures) {
        REQUIRE(p.tag_index < m.tags.size());
        const ag4::TagInstance& t = m.tags[p.tag_index];
        CHECK(p.tag_id == t.id);
        REQUIRE(p.item_index < t.items.size());
        CHECK(p.item_id == t.items[p.item_index].id);
        CHECK(t.items[p.item_index].kind == ag4::ItemKind::Picture);
        CHECK(p.id != 0);
    }
    CHECK(m.tags[m.pictures[0].tag_index].type == TagType::AsfMetadataLibrary);
    CHECK(m.tags[m.pictures[1].tag_index].type == TagType::AsfExtended);
    CHECK(m.pictures[0].id != m.pictures[1].id);
}

TEST_CASE("asf reader: the general fields in the order Content, Extended, Metadata, Library") {
    ab::FileSpec spec;
    spec.title = "Content Title";
    spec.author = "Content Artist";
    spec.copyright = "(c) me";
    spec.description = "Content comment";
    spec.extended = {ab::string_attr("Title", "Extended Title"), ab::string_attr("WM/AlbumTitle", "Album"), ab::string_attr("WM/AlbumArtist", "Album Artist"),
                     ab::string_attr("WM/Composer", "Composer"), ab::string_attr("WM/Genre", "Rock"), ab::string_attr("WM/Year", "2020-05-17"),
                     ab::string_attr("WM/TrackNumber", "3/12"), ab::string_attr("WM/PartOfSet", "1/2"), ab::string_attr("WM/Lyrics", "la la"),
                     ab::string_attr("WM/EncodingSettings", "Lavf"), ab::string_attr("WM/BeatsPerMinute", "120"), ab::string_attr("WM/ISRC", "USRC17607839"),
                     ab::dword_attr("WM/SharedUserRating", 75)};
    spec.metadata = {ab::string_attr("WM/Publisher", "ignored")};
    spec.library = {ab::string_attr("WM/Conductor", "ignored")};
    const FileModel m = read(ab::build(spec).bytes);
    using ag4::Field;
    CHECK(field(m, Field::Title) == std::vector<std::string>{"Content Title"});   // Content Description first
    CHECK(field(m, Field::Artist) == std::vector<std::string>{"Content Artist"});
    CHECK(field(m, Field::Album) == std::vector<std::string>{"Album"});
    CHECK(field(m, Field::AlbumArtist) == std::vector<std::string>{"Album Artist"});
    CHECK(field(m, Field::Composer) == std::vector<std::string>{"Composer"});
    CHECK(field(m, Field::Genre) == std::vector<std::string>{"Rock"});
    CHECK(field(m, Field::Date) == std::vector<std::string>{"2020-05-17"});
    CHECK(field(m, Field::Year) == std::vector<std::string>{"2020"});
    CHECK(field(m, Field::Track) == std::vector<std::string>{"3"});
    CHECK(field(m, Field::TrackTotal) == std::vector<std::string>{"12"});
    CHECK(field(m, Field::Disc) == std::vector<std::string>{"1"});
    CHECK(field(m, Field::DiscTotal) == std::vector<std::string>{"2"});
    CHECK(field(m, Field::Comment) == std::vector<std::string>{"Content comment"});
    CHECK(field(m, Field::Lyrics) == std::vector<std::string>{"la la"});
    CHECK(field(m, Field::Copyright) == std::vector<std::string>{"(c) me"});
    CHECK(field(m, Field::Encoder) == std::vector<std::string>{"Lavf"});
    CHECK(field(m, Field::Bpm) == std::vector<std::string>{"120"});
    CHECK(field(m, Field::Isrc) == std::vector<std::string>{"USRC17607839"});
    CHECK(field(m, Field::Rating) == std::vector<std::string>{"75"});
    CHECK(field(m, Field::Compilation).empty());
    CHECK(field(m, Field::ReplayGainTrack).empty());
}

TEST_CASE("asf reader: a field missing from one object is taken from the next") {
    ab::FileSpec spec;
    spec.extended = {ab::string_attr("WM/AlbumTitle", "From Extended")};
    spec.metadata = {ab::string_attr("WM/AlbumTitle", "From Metadata"), ab::string_attr("WM/Composer", "Composer from Metadata")};
    spec.library = {ab::string_attr("WM/Composer", "Composer from Library"), ab::string_attr("WM/Genre", "Genre from Library")};
    const FileModel m = read(ab::build(spec).bytes);
    using ag4::Field;
    CHECK(field(m, Field::Album) == std::vector<std::string>{"From Extended"});
    CHECK(field(m, Field::Composer) == std::vector<std::string>{"Composer from Metadata"});
    CHECK(field(m, Field::Genre) == std::vector<std::string>{"Genre from Library"});
    CHECK(field(m, Field::Title).empty());   // empty strings are no values
}

TEST_CASE("asf reader: only attributes of the whole file feed the fields; the track number and genre forms") {
    ab::FileSpec spec;
    ab::Attr bound = ab::string_attr("WM/AlbumTitle", "Of stream 1");
    bound.stream = 1;
    spec.metadata = {bound};
    spec.extended = {ab::string_attr("WM/Track", "4"), ab::string_attr("WM/GenreID", "(17)")};
    FileModel m = read(ab::build(spec).bytes);
    using ag4::Field;
    CHECK(field(m, Field::Album).empty());
    CHECK(field(m, Field::Track) == std::vector<std::string>{"5"});   // WM/Track counts from 0
    CHECK(field(m, Field::Genre) == std::vector<std::string>{"Rock"});
    spec.extended = {ab::string_attr("WM/Track", "4"), ab::string_attr("WM/TrackNumber", "9")};
    m = read(ab::build(spec).bytes);
    CHECK(field(m, Field::Track) == std::vector<std::string>{"9"});   // WM/TrackNumber first
    spec.extended = {ab::string_attr("WM/Track", "x")};
    m = read(ab::build(spec).bytes);
    CHECK(field(m, Field::Track) == std::vector<std::string>{"x"});
    spec.extended = {ab::string_attr("WM/Genre", "Pop"), ab::string_attr("WM/GenreID", "(17)")};
    m = read(ab::build(spec).bytes);
    CHECK(field(m, Field::Genre) == std::vector<std::string>{"Pop"});
}

TEST_CASE("asf reader: a file that is not ASF, and a header that cannot be used") {
    ab::Bytes good = ab::build(ab::FileSpec{}).bytes;
    SECTION("not ASF") {
        ab::Bytes bad = good;
        bad[0] = std::byte{0};
        CHECK(status_of(bad) == AG4_UNSUPPORTED_FORMAT);
        CHECK(status_of({}) == AG4_UNSUPPORTED_FORMAT);
        CHECK(status_of(ab::Bytes(20, std::byte{0})) == AG4_UNSUPPORTED_FORMAT);
    }
    SECTION("a Header Object smaller than 30 bytes or larger than the file") {
        ab::Bytes small = good;
        put_at(small, 16, 29, 8);
        CHECK(status_of(small) == AG4_INVALID_STRUCTURE);
        ab::Bytes huge = good;
        put_at(huge, 16, good.size() + 1, 8);
        CHECK(status_of(huge) == AG4_INVALID_STRUCTURE);
        ab::Bytes cut(good.begin(), good.begin() + 200);   // the header does not fit the file
        CHECK(status_of(cut) == AG4_INVALID_STRUCTURE);
    }
    SECTION("a header of exactly 30 bytes is a file without objects") {
        ab::Bytes h(good.begin(), good.begin() + 30);
        put_at(h, 16, 30, 8);
        put_at(h, 24, 0, 4);
        FileModel m = read(h);
        CHECK(m.format.container == Container::Asf);
        CHECK(m.format.codec == Codec::Unknown);
        CHECK(has(m, Severity::Warning, "no File Properties"));
        CHECK(has(m, Severity::Warning, "no Data Object"));
        CHECK(m.audio_ranges.ranges.empty());
    }
}

TEST_CASE("asf reader: findings in the header are warnings and the reader keeps what it has") {
    ab::FileSpec spec;
    const ab::Built b = ab::build(spec);
    SECTION("the second reserved byte") {
        ab::Bytes f = b.bytes;
        f[29] = std::byte{9};
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "reserved byte"));
        CHECK(m.format.codec == Codec::Wma);
    }
    SECTION("a wrong object count") {
        ab::Bytes f = b.bytes;
        put_at(f, 24, 7, 4);
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "counts 7 objects"));
    }
    SECTION("a second File Properties Object: the first counts") {
        ab::FileSpec s;
        ab::Built orig = ab::build(s);
        const ab::MemorySource src(orig.bytes);
        ag4::Budget budget{ag4::Limits{}};
        const ag4::AsfObjectWalk w = ag4::walk_asf_objects(src, 30, orig.header_size, 100, budget);
        const ab::Bytes fp(orig.bytes.begin() + static_cast<std::ptrdiff_t>(w.objects[0].range.offset),
                           orig.bytes.begin() + static_cast<std::ptrdiff_t>(w.objects[0].range.end()));
        ab::FileSpec spec2;
        spec2.header_children = {fp};
        const FileModel m = read(ab::build(spec2).bytes);
        CHECK(has(m, Severity::Warning, "second File Properties"));
        CHECK(m.audio.samples == 52920);
        const LayoutNode& header = m.layout.children[0];
        CHECK(child(header, "File Properties", 1)->state == Understanding::Opaque);
    }
    SECTION("unknown objects are skipped") {
        ab::FileSpec s;
        s.header_children = {ab::object("00112233-4455-6677-8899-AABBCCDDEEFF", ab::Bytes(10, std::byte{1}))};
        const FileModel m = read(ab::build(s).bytes);
        CHECK(has(m, Severity::Info, "unknown type 00112233-4455-6677-8899-AABBCCDDEEFF"));
        CHECK(warnings(m) == 0);
        CHECK(child(m.layout.children[0], "unknown object")->state == Understanding::Opaque);
    }
    SECTION("the Compatibility Object is known (profile 2, mode 1)") {
        ab::FileSpec s;
        s.extension_children = {ab::object("26F18B5D-4584-47EC-9F5F-0E651F0452C9", bytes_of({2, 1}))};
        const FileModel m = read(ab::build(s).bytes);
        CHECK(m.diagnostics.entries().empty());
        const LayoutNode* extension = child(m.layout.children[0], "Header Extension");
        REQUIRE(extension);
        CHECK(child(*extension, "Compatibility")->state == Understanding::Understood);
    }
    SECTION("the reserved fields of the Header Extension Object") {
        ab::FileSpec s;
        const ab::Built c = ab::build(s);
        ab::Bytes f = c.bytes;
        const ab::MemorySource src(f);
        ag4::Budget budget{ag4::Limits{}};
        const ag4::AsfObjectWalk w = ag4::walk_asf_objects(src, 30, c.header_size, 100, budget);
        const uint64_t he = w.objects[2].range.offset;
        put_at(f, he + 24 + 16, 7, 2);
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "6 expected"));
    }
    SECTION("the Digital Signature and the encryption objects") {
        ab::FileSpec s;
        s.header_children = {ab::object("2211B3FC-BD23-11D2-B4B7-00A0C955FC6E", ab::Bytes(20, std::byte{3}))};
        FileModel m = read(ab::build(s).bytes);
        CHECK(has(m, Severity::Info, "digital signature"));
        s.header_children = {ab::object("2211B3FB-BD23-11D2-B4B7-00A0C955FC6E", ab::Bytes(20, std::byte{3})),
                             ab::object("298AE614-2622-4C17-B935-DAE07EE9289C", ab::Bytes(20, std::byte{3}))};
        m = read(ab::build(s).bytes);
        CHECK(has(m, Severity::Info, "protected"));
        size_t n = 0;
        for (const ag4::Diagnostic& d : m.diagnostics.entries())
            if (d.text.find("protected") != std::string::npos) ++n;
        CHECK(n == 1);   // reported once
    }
}

TEST_CASE("asf reader: an object in the header whose size does not fit ends the header's children") {
    ab::FileSpec spec;
    spec.header_children = {ab::padding_object(60)};
    const ab::Built b = ab::build(spec);
    ab::Bytes f = b.bytes;
    // make the last header child (the padding object) claim more bytes than the header has left
    const uint64_t pad_at = b.header_size - 84;
    put_at(f, pad_at + 16, 500, 8);
    const FileModel m = read(f);
    CHECK(has(m, Severity::Warning, "it is cut there"));
    const LayoutNode& header = m.layout.children[0];
    CHECK(header.state == Understanding::Damaged);
    CHECK(child(header, "damaged object")->state == Understanding::Damaged);
    CHECK(m.format.codec == Codec::Wma);   // what was read before it is kept

    // a size below 24
    ab::Bytes g = b.bytes;
    put_at(g, pad_at + 16, 10, 8);
    const FileModel n = read(g);
    CHECK(has(n, Severity::Warning, "at least 24"));

    // bytes at the end of the header that are too few for an object
    ab::Bytes h = b.bytes;
    put_at(h, pad_at + 16, 84 - 10, 8);   // the padding object ends 10 bytes early: ten bytes stand where an object header would
    const FileModel o = read(h);
    CHECK(has(o, Severity::Warning, "too few"));
}

TEST_CASE("asf reader: the Data Object") {
    ab::FileSpec spec;
    const ab::Built b = ab::build(spec);
    const uint64_t d = b.data_offset;
    SECTION("a count that differs from File Properties") {
        ab::Bytes f = b.bytes;
        put_at(f, d + 40, b.packet_count + 1, 8);
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "counts"));
        CHECK(m.audio_ranges.ranges.size() == 1);
    }
    SECTION("the reserved field and the file ID") {
        ab::Bytes f = b.bytes;
        put_at(f, d + 48, 0, 2);
        put_at(f, d + 24, 0x55, 1);
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "0x0101"));
        CHECK(has(m, Severity::Info, "file ID"));
    }
    SECTION("a Data Object that runs past the file is cut there") {
        ab::Bytes f(b.bytes.begin(), b.bytes.begin() + static_cast<std::ptrdiff_t>(d + 50 + 3200 * 2 + 100));
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "the audio ends with the file"));
        REQUIRE(m.audio_ranges.ranges.size() == 1);
        CHECK(m.audio_ranges.ranges[0].offset == d + 50);
        CHECK(m.audio_ranges.ranges[0].length == 3200 * 2 + 100);
        CHECK(m.audio_ranges.limit == f.size());
        CHECK(child(m.layout, "Data Object")->state == Understanding::Damaged);
    }
    SECTION("a Data Object smaller than its 50 header bytes") {
        ab::Bytes f = b.bytes;
        put_at(f, d + 16, 40, 8);
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "less than its 50 header bytes"));
        CHECK(m.audio_ranges.ranges.empty());
        CHECK(m.audio_ranges.exact);
    }
    SECTION("a Data Object of exactly 50 bytes has no audio") {
        ab::Bytes f(b.bytes.begin(), b.bytes.begin() + static_cast<std::ptrdiff_t>(d + 50));
        put_at(f, d + 16, 50, 8);
        const FileModel m = read(f);
        CHECK(m.audio_ranges.ranges.empty());
        CHECK(m.audio_ranges.exact);
        CHECK(names(*child(m.layout, "Data Object")) == std::vector<std::string>{"header"});
    }
    SECTION("an unfinished recording: the Broadcast flag and a Data Object size of 50 or 0 extend the Data Object to the end of the file") {
        ab::FileSpec s;
        s.broadcast = true;
        s.simple_index = false;
        const ab::Built u = ab::build(s);
        for (const uint64_t declared : {uint64_t{50}, uint64_t{0}}) {
            ab::Bytes f = ab::unfinished_recording(u);
            put_at(f, u.data_offset + 16, declared, 8);
            const FileModel m = read(f);
            REQUIRE(m.audio_ranges.ranges.size() == 1);
            CHECK(m.audio_ranges.ranges[0].offset == u.data_offset + 50);
            CHECK(m.audio_ranges.ranges[0].length == f.size() - u.data_offset - 50);
            CHECK(m.audio_ranges.exact);
            CHECK(m.audio_ranges.limit == f.size());
            CHECK(m.audio.samples == 0);   // the play duration is not valid with the Broadcast flag
            CHECK(has(m, Severity::Warning, "unfinished recording"));
            CHECK(has(m, Severity::Warning, "Broadcast flag is set: the play duration"));
            CHECK(names(m.layout) == std::vector<std::string>{"Header Object", "Data Object"});
            const LayoutNode& data = m.layout.children[1];
            CHECK(data.state == Understanding::Understood);
            CHECK(data.range.end() == f.size());
            CHECK(names(data) == std::vector<std::string>{"header", "packets"});
        }
    }
    SECTION("the same sizes without the Broadcast flag, or another size with it, stay as the specification says") {
        ab::FileSpec s;
        s.simple_index = false;
        ab::Bytes f = ab::build(s).bytes;   // a finished file with the Data Object size set to 50 by hand
        const uint64_t data_at = ab::build(s).data_offset;
        put_at(f, data_at + 16, 50, 8);
        FileModel m = read(f);
        CHECK(m.audio_ranges.ranges.empty());
        CHECK(!has(m, Severity::Warning, "unfinished recording"));
        CHECK(has(m, Severity::Warning, "it is cut there"));   // the packets are read as an object with an impossible size
        ab::FileSpec bs;
        bs.broadcast = true;
        bs.simple_index = false;
        const ab::Built u = ab::build(bs);
        ab::Bytes g = u.bytes;
        put_at(g, u.data_offset + 16, 51, 8);
        m = read(g);
        CHECK(!has(m, Severity::Warning, "unfinished recording"));
        CHECK(m.audio_ranges.ranges.size() == 1);   // a Data Object of 51 bytes: one byte of packets
        CHECK(m.audio_ranges.ranges[0].length == 1);
    }
    SECTION("no Data Object") {
        ab::Bytes f(b.bytes.begin(), b.bytes.begin() + static_cast<std::ptrdiff_t>(b.header_size));
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "no Data Object"));
        CHECK(m.audio_ranges.ranges.empty());
    }
    SECTION("a second Data Object") {
        ab::FileSpec s;
        s.top_level_after_data = {ab::object(ab::id::kData, ab::Bytes(26, std::byte{0}))};
        const FileModel m = read(ab::build(s).bytes);
        CHECK(has(m, Severity::Warning, "second Data Object"));
        CHECK(m.audio_ranges.ranges.size() == 1);
    }
}

TEST_CASE("asf reader: what stands behind the Data Object") {
    SECTION("an unknown object between the Data Object and the index") {
        ab::FileSpec s;
        s.top_level_after_data = {ab::object("00112233-4455-6677-8899-AABBCCDDEEFF", ab::Bytes(40, std::byte{7}))};
        const FileModel m = read(ab::build(s).bytes);
        CHECK(names(m.layout) == std::vector<std::string>{"Header Object", "Data Object", "unknown object", "Simple Index Object"});
        CHECK(has(m, Severity::Info, "top-level object of unknown type"));
        CHECK(warnings(m) == 0);
        CHECK(m.audio_ranges.ranges.size() == 1);
    }
    SECTION("a header object out of place behind the Data Object") {
        ab::FileSpec s;
        s.top_level_after_data = {ab::content_description("Evil", "", "", "", "")};
        const FileModel m = read(ab::build(s).bytes);
        CHECK(has(m, Severity::Warning, "belongs inside the Header Object"));
        CHECK(m.tags.size() == 1);   // only the header's Content Description Object is a tag
    }
    SECTION("bytes at the end of the file") {
        ab::Bytes f = ab::build(ab::FileSpec{}).bytes;
        f.insert(f.end(), 10, std::byte{0});
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "too few for an object header"));
        CHECK(m.layout.children.back().name == "trailing bytes");
        CHECK(m.layout.children.back().state == Understanding::Opaque);
    }
    SECTION("an object past the end of the file") {
        ab::Bytes f = ab::build(ab::FileSpec{}).bytes;
        f.resize(f.size() - 7);
        const FileModel m = read(f);
        CHECK(has(m, Severity::Warning, "it is cut there"));
        CHECK(m.layout.children.back().name == "damaged object");
        CHECK(m.audio_ranges.ranges.size() == 1);   // the Data Object is whole
    }
}

TEST_CASE("asf reader: the limits") {
    ab::FileSpec spec;
    spec.extended = {ab::string_attr("A", "1"), ab::string_attr("B", "2"), ab::string_attr("C", "3")};
    const ab::Bytes f = ab::build(spec).bytes;
    SECTION("header objects") {
        ag4::ReaderOptions o;
        o.limits.max_items_per_tag = 4;   // the header has five children
        CHECK(status_of(f, o) == AG4_LIMIT_EXCEEDED);
        o.limits.max_items_per_tag = 5;
        CHECK(status_of(f, o) == 0);
        o.limits.max_items_per_tag = 2;   // three attributes in one object
        CHECK(status_of(f, o) == AG4_LIMIT_EXCEEDED);
    }
    SECTION("memory") {
        ag4::ReaderOptions o;
        o.limits.max_memory_per_handle = 512;
        CHECK(status_of(f, o) == AG4_LIMIT_EXCEEDED);
    }
    SECTION("tags and pictures") {
        ab::FileSpec s;
        s.extended = {ab::bytes_attr("WM/Picture", ab::picture_value(3, "image/png", "", kPng)), ab::bytes_attr("WM/Picture", ab::picture_value(4, "image/png", "", kPng))};
        ag4::ReaderOptions o;
        o.limits.max_pictures_per_file = 1;
        CHECK(status_of(ab::build(s).bytes, o) == AG4_LIMIT_EXCEEDED);
        o = ag4::ReaderOptions{};
        o.limits.max_tags_per_file = 1;   // Content Description and Extended
        s.extended = {ab::string_attr("A", "1")};
        CHECK(status_of(ab::build(s).bytes, o) == AG4_LIMIT_EXCEEDED);
    }
}

TEST_CASE("asf reader: a source that is a BlockCache of the caller is used as it is") {
    ab::Bytes f = ab::build(ab::FileSpec{}).bytes;
    const ab::MemorySource s(f);
    ag4::ReaderOptions o;
    o.source_is_cached = true;
    const FileModel m = ag4::read_asf(s, o);
    CHECK(m.audio.sample_rate == 44100);
}

TEST_CASE("asf reader: tags in front of the Header Object and behind the last object are read as for WAV, FLAC and MP4") {
    ab::FileSpec spec;
    spec.title = "";
    const ab::Built b = ab::build(spec);
    const ab::Bytes id3 = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'F', 'r', 'o', 'n', 't'}), 0, 3));
    SECTION("an ID3v2 tag in front") {
        ab::Bytes f = id3;
        f.insert(f.end(), b.bytes.begin(), b.bytes.end());
        const FileModel m = read(f);
        CHECK(m.format.container == Container::Asf);
        CHECK(m.format.codec == Codec::Wma);
        REQUIRE(tags_of(m, TagType::Id3v2_3).size() == 1);
        const ag4::TagInstance& t = *tags_of(m, TagType::Id3v2_3)[0];
        CHECK(t.position == ag4::TagPosition::Start);
        CHECK(t.range.offset == 0);
        CHECK(t.range.length == id3.size());
        CHECK(m.tags.front().type == TagType::Id3v2_3);   // file order
        CHECK(has(m, Severity::Info, "no place for a tag in front of the Header Object"));
        CHECK(warnings(m) == 0);
        // everything shifts by the tag
        REQUIRE(m.audio_ranges.ranges.size() == 1);
        CHECK(m.audio_ranges.ranges[0].offset == id3.size() + b.data_offset + 50);
        CHECK(m.audio_ranges.ranges[0].length == b.data_size - 50);
        CHECK(names(m.layout) == std::vector<std::string>{"id3v2", "Header Object", "Data Object", "Simple Index Object"});
        // the ASF has no Title: the ID3v2 tag gives it
        CHECK(field(m, ag4::Field::Title) == std::vector<std::string>{"Front"});
    }
    SECTION("the ASF tags come before the ID3v2 tag in the fields") {
        ab::FileSpec s;
        s.title = "From ASF";
        ab::Bytes f = id3;
        const ab::Bytes asf = ab::build(s).bytes;
        f.insert(f.end(), asf.begin(), asf.end());
        const FileModel m = read(f);
        CHECK(field(m, ag4::Field::Title) == std::vector<std::string>{"From ASF"});
    }
    SECTION("ID3v1 and APE tags behind the last object") {
        ab::Bytes f = b.bytes;
        const ab::Bytes v1 = mb::id3v1();
        f.insert(f.end(), v1.begin(), v1.end());
        const FileModel m = read(f);
        REQUIRE(tags_of(m, TagType::Id3v1).size() == 1);
        CHECK(tags_of(m, TagType::Id3v1)[0]->position == ag4::TagPosition::End);
        CHECK(tags_of(m, TagType::Id3v1)[0]->range.offset == b.bytes.size());
        CHECK(has(m, Severity::Info, "no place for a tag behind the last object"));
        CHECK(names(m.layout).back() == "id3v1");
        // the audio range and the Simple Index Object are as without the tag
        REQUIRE(m.audio_ranges.ranges.size() == 1);
        CHECK(m.audio_ranges.ranges[0].offset == b.data_offset + 50);
        CHECK(m.audio_ranges.ranges[0].length == b.data_size - 50);
        CHECK(child(m.layout, "Simple Index Object") != nullptr);
        CHECK(warnings(m) == 0);
    }
    SECTION("a trailing tag does not become part of an unfinished recording") {
        ab::FileSpec s;
        s.broadcast = true;
        s.simple_index = false;
        const ab::Built u = ab::build(s);
        ab::Bytes f = ab::unfinished_recording(u);
        const ab::Bytes v1 = mb::id3v1();
        f.insert(f.end(), v1.begin(), v1.end());
        const FileModel m = read(f);
        REQUIRE(m.audio_ranges.ranges.size() == 1);
        CHECK(m.audio_ranges.ranges[0].offset == u.data_offset + 50);
        CHECK(m.audio_ranges.ranges[0].length == u.bytes.size() - u.data_offset - 50);   // up to the tag
        CHECK(m.audio_ranges.limit == u.bytes.size());
        CHECK(tags_of(m, TagType::Id3v1).size() == 1);
    }
    SECTION("a trailing tag counts against max_tags_per_file with the tags inside") {
        ab::Bytes f = b.bytes;
        const ab::Bytes v1 = mb::id3v1();
        f.insert(f.end(), v1.begin(), v1.end());
        ag4::ReaderOptions o;
        o.limits.max_tags_per_file = 1;   // the Content Description Object and the ID3v1 tag
        CHECK(status_of(f, o) == AG4_LIMIT_EXCEEDED);
        o.limits.max_tags_per_file = 2;
        CHECK(status_of(f, o) == 0);
    }
    SECTION("the tags count against max_tags_per_file") {
        ab::Bytes f = id3;
        f.insert(f.end(), b.bytes.begin(), b.bytes.end());
        ag4::ReaderOptions o;
        o.limits.max_tags_per_file = 1;   // the Content Description Object and the ID3v2 tag
        CHECK(status_of(f, o) == AG4_LIMIT_EXCEEDED);
    }
}

TEST_CASE("asf reader: a Header Extension Object inside the Header Extension Object is out of place and does not recurse") {
    // each level is a Header Extension Object of 46 bytes holding the next one: 2,000 levels crashed the first version with a stack overflow
    const auto nested = [](size_t levels) {
        ab::Bytes inner;   // the innermost: an empty Header Extension Object
        {
            ab::Bytes payload = ab::guid(ab::id::kReserved1);
            for (const int v : {6, 0, 0, 0, 0, 0}) payload.push_back(static_cast<std::byte>(v));
            inner = ab::object(ab::id::kHeaderExtension, payload);
        }
        for (size_t i = 1; i < levels; ++i) {
            ab::Bytes payload = ab::guid(ab::id::kReserved1);
            payload.push_back(std::byte{6});
            payload.push_back(std::byte{0});
            for (int k = 0; k < 4; ++k) payload.push_back(static_cast<std::byte>((inner.size() >> (8 * k)) & 0xFF));
            payload.insert(payload.end(), inner.begin(), inner.end());
            inner = ab::object(ab::id::kHeaderExtension, payload);
        }
        return inner;
    };
    ab::FileSpec spec;
    spec.header_children = {nested(2000)};
    const ab::Bytes f = ab::build(spec).bytes;
    const FileModel m = read(f);
    CHECK(has(m, Severity::Warning, "out of place"));
    CHECK(m.format.codec == Codec::Wma);
    // the outer extension of the file holds the builder's children; the nested one at the header level has its first child skipped
    const LayoutNode& header = m.layout.children[0];
    const LayoutNode* ext = child(header, "Header Extension", 1);
    REQUIRE(ext);
    CHECK(child(*ext, "Header Extension")->state == Understanding::Opaque);
    // two levels: one warning for the inner one
    ab::FileSpec two;
    two.header_children = {nested(2)};
    const FileModel n = read(ab::build(two).bytes);
    size_t out_of_place = 0;
    for (const ag4::Diagnostic& d : n.diagnostics.entries())
        if (d.text.find("out of place") != std::string::npos) ++out_of_place;
    CHECK(out_of_place == 1);
}

TEST_CASE("asf reader: a tag-like pattern inside a Data Object that fits is no tag") {
    ab::FileSpec spec;
    spec.simple_index = false;
    ab::Built b = ab::build(spec);
    ab::Bytes f = b.bytes;
    // "TAG" 128 bytes before the end of the file, inside the last packet: the ID3v1 signature, but the Data Object fits the file
    const size_t at = f.size() - 128;
    f[at] = std::byte{'T'};
    f[at + 1] = std::byte{'A'};
    f[at + 2] = std::byte{'G'};
    const FileModel m = read(f);
    CHECK(tags_of(m, TagType::Id3v1).empty());
    REQUIRE(m.audio_ranges.ranges.size() == 1);
    CHECK(m.audio_ranges.ranges[0].offset == b.data_offset + 50);
    CHECK(m.audio_ranges.ranges[0].length == b.data_size - 50);
    CHECK(warnings(m) == 0);
    // the same pattern behind a Simple Index Object is a tag
    ab::FileSpec indexed;
    ab::Bytes g = ab::build(indexed).bytes;
    const ab::Bytes v1 = mb::id3v1();
    g.insert(g.end(), v1.begin(), v1.end());
    CHECK(tags_of(read(g), TagType::Id3v1).size() == 1);
}

TEST_CASE("asf reader: the Language List stands wherever it likes in the Header Extension Object, the first one counts") {
    ab::Attr lib = ab::string_attr("L", "x");
    lib.language = 1;
    ab::FileSpec spec;
    spec.library = {lib};
    spec.extension_children = {ab::language_list({"en-US", "de-DE"})};   // behind the Library Object
    FileModel m = read(ab::build(spec).bytes);
    const ag4::TagInstance* tag = tags_of(m, TagType::AsfMetadataLibrary).at(0);
    CHECK(tag->items.at(0).language == "de-DE");
    // a second list is ignored
    spec.extension_children = {ab::language_list({"en-US", "de-DE"}), ab::language_list({"fr-FR", "es-ES"})};
    m = read(ab::build(spec).bytes);
    CHECK(tags_of(m, TagType::AsfMetadataLibrary).at(0)->items.at(0).language == "de-DE");
}

TEST_CASE("asf reader: the packet count is not compared with a Broadcast file, and a damaged header gives no count warning") {
    ab::FileSpec spec;
    spec.broadcast = true;
    spec.simple_index = false;
    const ab::Built b = ab::build(spec);
    ab::Bytes f = b.bytes;
    put_at(f, b.data_offset + 40, 5, 8);   // the Data Object counts 5 packets, File Properties 0xFFFFFFFF
    CHECK(!has(read(f), Severity::Warning, "counts"));

    ab::FileSpec plain;
    plain.header_children = {ab::padding_object(60)};
    const ab::Built c = ab::build(plain);
    ab::Bytes g = c.bytes;
    put_at(g, c.header_size - 84 + 16, 500, 8);   // the last header child does not fit
    put_at(g, 24, 9, 4);                          // and the count is wrong too
    const FileModel m = read(g);
    CHECK(has(m, Severity::Warning, "it is cut there"));
    CHECK(!has(m, Severity::Warning, "counts 9 objects"));   // a count is compared when the children fill the header only
}

TEST_CASE("asf reader: the memory of the analysis is charged") {
    ab::FileSpec normal;
    ab::Bytes f = ab::build(normal).bytes;
    ag4::ReaderOptions o;
    o.limits.max_memory_per_handle = 1 << 20;
    CHECK(status_of(f, o) == 0);   // a normal file stays below 1 MiB
    // 20,000 empty Padding Objects in the header: the objects and their layout nodes together exceed 1 MiB
    ab::FileSpec many;
    for (int i = 0; i < 20000; ++i) many.header_children.push_back(ab::padding_object(0));
    const ab::Bytes g = ab::build(many).bytes;
    CHECK(status_of(g, o) == AG4_LIMIT_EXCEEDED);
    CHECK(status_of(g, ag4::ReaderOptions{}) == 0);   // and the default limit allows them
}

TEST_CASE("asf reader: the duration that is shorter than a sample is told apart from one that does not fit") {
    ab::FileSpec spec;
    ab::Built b = ab::build(spec);
    ab::Bytes f = b.bytes;
    put_at(f, kFp + 40, 3100ull * 10000 + 3, 8);
    const FileModel m = read(f);
    CHECK(m.audio.samples == 0);
    CHECK(has(m, Severity::Warning, "shorter than one sample"));
    CHECK(!has(m, Severity::Warning, "does not fit"));
}
