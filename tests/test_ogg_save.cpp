// SPDX-License-Identifier: LGPL-2.1-or-later
// Writing the tags of Ogg files through the C API (step 9, Task 3).  The expected files are those of tools/check/ogg_write_reference.py
// (tests/data/ogg_write/vectors.txt) or are put together by bytes here.
#include "catch2/catch_amalgamated.hpp"

#include "session/file.hpp"
#include "formats/ogg_reader.hpp"
#include "support/flac_builder.hpp"
#include "support/memory_io.hpp"
#include "support/ogg_vectors.hpp"
#include "support/tag_save.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace ov = testsupport::oggv;
using namespace tagsave;

const Bytes& input(std::string_view name) {   // by value: gcc 13 takes a reference parameter for the source of the result (-Wdangling-reference)
    return ov::vectors().inputs.at(std::string(name));
}
bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
bool holds(const Bytes& b, const std::string& s) { return std::search(b.begin(), b.end(), s.begin(), s.end(), [](std::byte x, char c) { return x == static_cast<std::byte>(c); }) != b.end(); }

int64_t comment_of(const Handle& h) { return tag_of(h, {AG4_TAG_VORBIS_COMMENT}); }

// The coded sound: the page bodies of the audio streams without the comment packet.
Bytes sound(const Bytes& b) {
    const ag4::MemorySource src(b);
    Bytes out;
    for (const ag4::ByteRange& r : ag4::compute_ogg_audio_ranges(src, ag4::read_ogg(src, ag4::ReaderOptions()), ag4::Limits()).ranges)
        out.insert(out.end(), b.begin() + static_cast<std::ptrdiff_t>(r.offset), b.begin() + static_cast<std::ptrdiff_t>(r.end()));
    REQUIRE(!out.empty());
    return out;
}

struct Options {
    ag4_config* config = nullptr;
    ag4_call_options call{};
    explicit Options(std::initializer_list<std::pair<int32_t, int64_t>> values) {
        REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
        for (const auto& [option, value] : values) REQUIRE(ag4_config_set_int(config, option, value, nullptr) == AG4_OK);
        call.struct_size = sizeof call;
        call.config = config;
    }
    Options(const Options&) = delete;
    Options& operator=(const Options&) = delete;
    ~Options() { ag4_config_free(config); }
};

struct Saved {
    ag4_status status = AG4_OK;
    std::string message;   // of the refusal
    int32_t kind = 0;
};
Saved save_with(const Handle& h, std::initializer_list<std::pair<int32_t, int64_t>> options = {}) {
    const Options o(options);
    ag4_save_report report{};
    report.struct_size = sizeof report;
    ag4_error* e = nullptr;
    Saved s;
    s.status = ag4_save_changes(h.file, &o.call, &report, &e);
    if (e) s.message = message_of(e);
    s.kind = report.strategy;
    return s;
}

void set_field(const Handle& h, int64_t tag, int32_t field, const std::string& value) { REQUIRE(ag4_set_tag_field(h.file, tag, field, value.c_str(), nullptr) == AG4_OK); }
int64_t add_tag(const Handle& h, int32_t type) {
    int64_t id = 0;
    REQUIRE(ag4_add_tag(h.file, type, &id, nullptr) == AG4_OK);
    return id;
}
int64_t add_picture(const Handle& h, int64_t tag, const Bytes& image, const std::string& description = "") {
    int64_t id = 0;
    REQUIRE(ag4_add_picture(h.file, tag, AG4_PICTURE_FRONT_COVER, description.c_str(), reinterpret_cast<const uint8_t*>(image.data()), static_cast<int32_t>(image.size()), &id, nullptr) == AG4_OK);
    return id;
}

}  // namespace

TEST_CASE("ogg save: every case of the reference through the calls per tag", "[ogg-write][api]") {
    std::map<std::string, Bytes> results;
    size_t saved = 0, refused = 0;
    for (const ov::Case& c : ov::vectors().cases) {
        INFO(c.name);
        const Bytes& b = c.input[0] == '=' ? results.at(c.input.substr(1)) : input(c.input);
        const TagFile f(b, "song.ogg");
        const int64_t tag = comment_of(f.h);
        if (tag == 0 || c.input == "damaged_fields") {   // no comment packet, or one that cannot be changed: refused by the call
            int64_t id = 0;
            CHECK((tag == 0 ? ag4_add_tag(f.h.file, AG4_TAG_VORBIS_COMMENT, &id, nullptr) : ag4_set_tag_field(f.h.file, tag, AG4_FIELD_TITLE, "x", nullptr)) == AG4_UNSUPPORTED);
            ++refused;
            continue;
        }
        if (c.result.starts_with("AG4_")) {   // the comment the model shows does not stand where the headers want it: refused by the save
            const ag4_status call = ag4_set_tag_field(f.h.file, tag, AG4_FIELD_TITLE, std::string(c.title, 'x').c_str(), nullptr);
            CHECK((call == AG4_UNSUPPORTED || (call == AG4_OK && save_with(f.h).status == AG4_UNSUPPORTED)));
            CHECK(f.contents() == b);
            ++refused;
            continue;
        }
        for (const ag4::TagInstance& t : f.h.file->model.tags)   // the reference writes the title alone
            for (const ag4::Item& i : t.items)
                if (!i.key.empty() && i.key != "TITLE") REQUIRE(ag4_remove_item(f.h.file, static_cast<int64_t>(i.id), nullptr) == AG4_OK);
        set_field(f.h, tag, AG4_FIELD_TITLE, std::string(c.title, 'x'));
        const Saved s = save_with(f.h, {{AG4_OPT_PADDING_OPUS_TAGS, c.room}});
        INFO(s.message);
        REQUIRE(s.status == AG4_OK);
        CHECK(s.kind == (c.result == "in-place" ? AG4_SAVE_IN_PLACE : AG4_SAVE_REBUILD));
        Bytes now = f.contents();
        CHECK(now.size() == c.length);
        CHECK(ov::sha(now) == c.sha256);
        ++saved;
        results[c.name] = std::move(now);
    }
    CHECK(saved == 140);
    CHECK(refused == 14);
}

TEST_CASE("ogg save: a removed comment leaves its packet with the vendor text and no field", "[ogg-write][api]") {
    const std::string codec = GENERATE(as<std::string>{}, "vorbis", "opus", "speex", "flac");
    INFO(codec);
    const TagFile f(input(codec), "song.ogg");
    REQUIRE(ag4_remove_tag(f.h.file, comment_of(f.h), nullptr) == AG4_OK);
    REQUIRE(save_with(f.h).status == AG4_OK);
    CHECK(has(messages(f.h), "stays without a field"));
    const Bytes now = f.contents();
    CHECK((now.size() == input(codec).size()) == (codec != "flac"));   // in place, but for FLAC, whose packet has no room
    CHECK(sound(now) == sound(input(codec)));
    CHECK(holds(now, "reference"));
    CHECK_FALSE(holds(now, "TITLE"));
    CHECK_FALSE(holds(now, "somebody"));
    REQUIRE(comment_of(f.h) != 0);
    set_field(f.h, comment_of(f.h), AG4_FIELD_TITLE, "again");
    REQUIRE(save_with(f.h).status == AG4_OK);
    CHECK(tag_field(f.h, comment_of(f.h), AG4_FIELD_TITLE) == "again");
}

TEST_CASE("ogg save: a damaged comment is removed, and a new one takes the place of a removed one", "[ogg-write][api]") {
    const std::string name = GENERATE(as<std::string>{}, "vorbis", "damaged_fields");
    INFO(name);
    const TagFile f(input(name), "song.ogg");
    int64_t id = 0;
    REQUIRE(ag4_add_tag(f.h.file, AG4_TAG_VORBIS_COMMENT, &id, nullptr) == AG4_UNSUPPORTED);   // there is one
    REQUIRE(ag4_remove_tag(f.h.file, comment_of(f.h), nullptr) == AG4_OK);
    const bool fresh = GENERATE(false, true);
    if (fresh) set_field(f.h, add_tag(f.h, AG4_TAG_VORBIS_COMMENT), AG4_FIELD_ARTIST, "new artist");
    REQUIRE(save_with(f.h).status == AG4_OK);
    const Bytes now = f.contents();
    CHECK(sound(now) == sound(input(name)));
    CHECK_FALSE(holds(now, "TITLE"));
    CHECK(holds(now, "AudioGenie4") == fresh);
    CHECK(tag_field(f.h, comment_of(f.h), AG4_FIELD_ARTIST) == (fresh ? "new artist" : "<NotFound>"));
}

TEST_CASE("ogg save: without an old page the bytes around it would become a page", "[ogg-write][api]") {
    const TagFile big(input("vorbis"), "song.ogg");
    set_field(big.h, comment_of(big.h), AG4_FIELD_TITLE, std::string(200000, 't'));   // the comment gets several pages
    REQUIRE(save_with(big.h).status == AG4_OK);
    const Bytes b = big.contents();
    const std::vector<ag4::OggPage> p = ov::pages_of(b);
    REQUIRE(p.size() > 4);
    REQUIRE(p[2].granule == -1);   // the second page of the comment
    const bool other = GENERATE(false, true);
    INFO("other bytes " << other);
    const auto at = [&](uint64_t offset) { return b.begin() + static_cast<std::ptrdiff_t>(offset); };
    const uint64_t half = p[2].offset + p[2].page_size / 2;
    // the first half of the page, the page, its second half: bytes that are no page, until the page between them goes
    Bytes file(at(0), at(half));
    file.insert(file.end(), at(p[2].offset), at(p[2].end()));
    file.insert(file.end(), at(half), b.end());
    if (other) file.at(static_cast<size_t>(half - 1)) ^= std::byte{1};   // the halves make no page
    const TagFile f(file, "song.ogg");
    REQUIRE(ag4_remove_tag(f.h.file, comment_of(f.h), nullptr) == AG4_OK);
    const Saved s = save_with(f.h, {{AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD}});
    if (other) {
        CHECK(s.status == AG4_OK);
        CHECK(sound(f.contents()) == sound(file));
        return;
    }
    CHECK(s.status == AG4_UNSUPPORTED);
    CHECK(has(s.message, "would become a page"));
    CHECK(f.contents() == file);
}

TEST_CASE("ogg save: a new comment that completes a false page in front of it", "[ogg-write][api]") {
    const Bytes& b = input("opus");
    const TagFile saved(b, "song.ogg");
    set_field(saved.h, comment_of(saved.h), AG4_FIELD_TITLE, "new title");
    REQUIRE(save_with(saved.h).status == AG4_OK);
    const Bytes with = saved.contents();
    const ag4::OggPage page = ov::pages_of(with).at(1);   // the page of the new comment
    const uint64_t at = ov::pages_of(b).at(1).offset;
    REQUIRE(page.offset == at);
    // a header whose body is that page, with the checksum it has then
    Bytes made(with.begin() + static_cast<std::ptrdiff_t>(at), with.begin() + static_cast<std::ptrdiff_t>(at + 26));
    made.push_back(static_cast<std::byte>(page.page_size / 255 + 1));
    for (uint32_t i = 0; i < page.page_size / 255; ++i) made.push_back(std::byte{255});
    made.push_back(static_cast<std::byte>(page.page_size % 255));
    const size_t header = made.size();
    made.insert(made.end(), with.begin() + static_cast<std::ptrdiff_t>(at), with.begin() + static_cast<std::ptrdiff_t>(page.end()));
    const uint32_t crc = ag4::ogg_page_crc(made);
    for (size_t i = 0; i < 4; ++i) made[22 + i] = static_cast<std::byte>(crc >> (8 * i) & 0xFF);
    REQUIRE(ag4::ogg_page_crc_ok(made));
    Bytes file(b);
    file.insert(file.begin() + static_cast<std::ptrdiff_t>(at), made.begin(), made.begin() + static_cast<std::ptrdiff_t>(header));

    const bool other = GENERATE(false, true);
    INFO("other title " << other);
    const TagFile f(file, "song.ogg");
    set_field(f.h, comment_of(f.h), AG4_FIELD_TITLE, other ? "a title" : "new title");
    const Saved s = save_with(f.h);
    if (other) {
        CHECK(s.status == AG4_OK);
        CHECK(sound(f.contents()) == sound(file));
        return;
    }
    CHECK(s.status == AG4_UNSUPPORTED);
    CHECK(has(s.message, "would become a page"));
    CHECK(f.contents() == file);
}

TEST_CASE("ogg save: a comment with a page without segments between its pages is read and written whole", "[ogg-write][api]") {
    const TagFile big(input("vorbis"), "song.ogg");
    set_field(big.h, comment_of(big.h), AG4_FIELD_TITLE, std::string(200000, 't'));   // the comment gets several pages
    set_field(big.h, comment_of(big.h), AG4_FIELD_COMPOSER, "behind the title");      // a new field, on the last one
    REQUIRE(save_with(big.h).status == AG4_OK);
    const Bytes b = big.contents();
    // behind its second page a page without segments; the pages behind get the next number
    Bytes file;
    const auto add = [&](Bytes page, uint32_t number) {
        for (size_t i = 0; i < 4; ++i) page[18 + i] = static_cast<std::byte>(number >> (8 * i) & 0xFF);
        const uint32_t crc = ag4::ogg_page_crc(page);
        for (size_t i = 0; i < 4; ++i) page[22 + i] = static_cast<std::byte>(crc >> (8 * i) & 0xFF);
        file.insert(file.end(), page.begin(), page.end());
    };
    const std::vector<ag4::OggPage> pages = ov::pages_of(b);
    REQUIRE(pages.size() > 4);
    REQUIRE(pages[3].continued);
    for (size_t i = 0; i < pages.size(); ++i) {
        const auto from = b.begin() + static_cast<std::ptrdiff_t>(pages[i].offset);
        add(Bytes(from, from + pages[i].page_size), pages[i].sequence + (i > 2 ? 1u : 0u));
        if (i != 2) continue;
        Bytes empty(from, from + 27);
        empty[26] = std::byte{0};
        add(empty, pages[i].sequence + 1u);
    }
    const TagFile f(file, "song.ogg");
    CHECK(tag_field(f.h, comment_of(f.h), AG4_FIELD_COMPOSER) == "behind the title");
    set_field(f.h, comment_of(f.h), AG4_FIELD_TITLE, "short");
    REQUIRE(save_with(f.h).status == AG4_OK);
    CHECK(tag_field(f.h, comment_of(f.h), AG4_FIELD_TITLE) == "short");
    CHECK(sound(f.contents()) == sound(b));
}

TEST_CASE("ogg save: changes that leave the comment as it is write nothing new", "[ogg-write][api]") {
    const TagFile f(input("vorbis"), "song.ogg");
    set_field(f.h, comment_of(f.h), AG4_FIELD_TITLE, "old title");
    REQUIRE(save_with(f.h).status == AG4_OK);
    CHECK(f.contents() == input("vorbis"));
    CHECK(has(messages(f.h), "leave the fields of the Vorbis comment as they are"));
}

TEST_CASE("ogg save: a cover comes and goes", "[ogg-write][api][picture]") {
    const std::string codec = GENERATE(as<std::string>{}, "vorbis", "opus", "speex", "flac", "wrap", "page_per_packet");
    INFO(codec);
    const Bytes& b = input(codec);
    const TagFile f(b, "song.ogg");
    Bytes cover = pictest::image("bilevel.png");
    cover.resize(cover.size() + 3'000'000, std::byte{0x5A});   // a picture over many pages
    add_picture(f.h, comment_of(f.h), cover, "the front");
    REQUIRE(save_with(f.h).status == AG4_OK);
    const Bytes with = f.contents();
    CHECK(with.size() > b.size() + cover.size() / 3 * 4);
    CHECK(sound(with) == sound(b));
    const std::vector<pictest::Pic> pictures = pictest::read_pictures(f.h.file);
    REQUIRE(pictures.size() == 1);
    CHECK(pictures[0].data == cover);
    CHECK(pictures[0].type == AG4_PICTURE_FRONT_COVER);
    CHECK(pictures[0].description == "the front");
    CHECK(pictures[0].mime == "image/png");
    REQUIRE(ag4_remove_picture(f.h.file, pictures[0].id, nullptr) == AG4_OK);
    REQUIRE(save_with(f.h, {{AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD}}).status == AG4_OK);
    CHECK(f.contents() == b);   // every page has its old number again
}

TEST_CASE("ogg save: a picture that is added and withdrawn, and one over a picture of the file", "[ogg-write][api][picture]") {
    const TagFile f(input("vorbis"), "song.ogg");
    const Bytes cover = pictest::image("bilevel.png");
    const int64_t first = add_picture(f.h, comment_of(f.h), cover);
    REQUIRE(ag4_remove_picture(f.h.file, first, nullptr) == AG4_OK);
    add_picture(f.h, comment_of(f.h), cover, "second");
    REQUIRE(save_with(f.h).status == AG4_OK);
    std::vector<pictest::Pic> pictures = pictest::read_pictures(f.h.file);
    REQUIRE(pictures.size() == 1);
    CHECK(pictures[0].description == "second");
    REQUIRE(ag4_remove_picture(f.h.file, pictures[0].id, nullptr) == AG4_OK);
    add_picture(f.h, comment_of(f.h), cover, "third");
    REQUIRE(save_with(f.h).status == AG4_OK);
    pictures = pictest::read_pictures(f.h.file);
    REQUIRE(pictures.size() == 1);
    CHECK(pictures[0].description == "third");
}

TEST_CASE("ogg save: the data behind the comments of OpusTags", "[ogg-write][api]") {
    const TagFile kept(input("opus_data"), "song.opus"), dropped(input("opus_binary"), "song.opus");
    for (const TagFile* f : {&kept, &dropped}) {
        set_field(f->h, comment_of(f->h), AG4_FIELD_TITLE, "a longer title than before");
        REQUIRE(save_with(f->h, {{AG4_OPT_PADDING_OPUS_TAGS, 100}}).status == AG4_OK);
    }
    CHECK(holds(kept.contents(), "a longer title than before\1data kept"));
    CHECK_FALSE(holds(dropped.contents(), "data not kept"));
    CHECK(holds(dropped.contents(), "a longer title than before" + std::string(100, '\0')));
}

TEST_CASE("ogg save: the tags around the pages", "[ogg-write][api]") {
    const std::string codec = GENERATE(as<std::string>{}, "vorbis", "opus", "speex", "flac", "group", "chain");
    INFO(codec);
    const Bytes& b = input(codec);
    const TagFile f(b, "song.ogg");
    set_field(f.h, add_tag(f.h, AG4_TAG_ID3V2_4), AG4_FIELD_TITLE, "in front");
    set_field(f.h, add_tag(f.h, AG4_TAG_APE2), AG4_FIELD_TITLE, "behind");
    set_field(f.h, add_tag(f.h, AG4_TAG_ID3V1), AG4_FIELD_TITLE, "last");
    const Saved first = save_with(f.h);
    INFO(first.message);
    REQUIRE(first.status == AG4_OK);
    CHECK(has(messages(f.h), "Ogg has no place for a tag around its pages"));
    const Bytes with = f.contents();
    CHECK(std::search(with.begin(), with.end(), b.begin(), b.end()) != with.end());   // the pages, byte for byte
    CHECK(tag_field(f.h, id3v2_of(f.h), AG4_FIELD_TITLE) == "in front");
    CHECK(tag_field(f.h, ape_of(f.h), AG4_FIELD_TITLE) == "behind");
    CHECK(tag_field(f.h, tag_of(f.h, {AG4_TAG_ID3V1}), AG4_FIELD_TITLE) == "last");

    set_field(f.h, comment_of(f.h), AG4_FIELD_ALBUM, std::string(200000, 'y'));   // the pages change between tags that stay
    REQUIRE(save_with(f.h).status == AG4_OK);
    CHECK(sound(f.contents()) == sound(b));
    CHECK(tag_field(f.h, ape_of(f.h), AG4_FIELD_TITLE) == "behind");

    for (const int64_t id : {id3v2_of(f.h), ape_of(f.h), tag_of(f.h, {AG4_TAG_ID3V1})}) REQUIRE(ag4_remove_tag(f.h.file, id, nullptr) == AG4_OK);
    REQUIRE(ag4_remove_tag_field(f.h.file, comment_of(f.h), AG4_FIELD_ALBUM, nullptr) == AG4_OK);
    REQUIRE(save_with(f.h, {{AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD}}).status == AG4_OK);
    CHECK(f.contents() == b);
}

TEST_CASE("ogg save: a file with an index of byte positions (Skeleton 4)", "[ogg-write][api]") {
    Bytes b = input("group");
    REQUIRE(holds(b, "fishead"));
    const std::vector<ag4::OggPage> pages = ov::pages_of(b);
    const auto version = GENERATE(uint8_t{3}, uint8_t{4});
    b[static_cast<size_t>(pages[0].body_offset()) + 8] = static_cast<std::byte>(version);
    ov::seal(b, pages[0]);
    const TagFile f(b, "video.ogv");
    set_field(f.h, comment_of(f.h), AG4_FIELD_TITLE, "short");
    REQUIRE(save_with(f.h).status == AG4_OK);
    CHECK_FALSE(has(messages(f.h), "Skeleton"));   // in place: every position holds
    set_field(f.h, comment_of(f.h), AG4_FIELD_TITLE, std::string(5000, 'l'));
    CHECK(save_with(f.h).status == (version == 4 ? AG4_OK_WITH_WARNINGS : AG4_OK));
    CHECK(has(messages(f.h), "Skeleton") == (version == 4));
    CHECK(sound(f.contents()) == sound(b));
}

TEST_CASE("ogg save: of a chain only the first piece changes, with an info", "[ogg-write][api]") {
    const Bytes& b = input("chain");
    const Bytes& second = input("opus");
    const TagFile f(b, "radio.ogg");
    set_field(f.h, comment_of(f.h), AG4_FIELD_TITLE, std::string(100000, 't'));
    REQUIRE(save_with(f.h).status == AG4_OK);
    CHECK(has(messages(f.h), "further pieces"));
    const Bytes now = f.contents();
    CHECK(Bytes(now.end() - static_cast<std::ptrdiff_t>(second.size()), now.end()) == Bytes(b.end() - static_cast<std::ptrdiff_t>(second.size()), b.end()));
}

TEST_CASE("ogg save: the pictures of a FLAC stream, every case of the reference", "[ogg-write][api][picture]") {
    std::map<std::string, Bytes> results;
    size_t refused = 0;
    for (const ov::FlacCase& c : ov::vectors().flac) {
        INFO(c.name);
        const Bytes b = c.input[0] == '=' ? results.at(c.input.substr(1)) : input(c.input);
        const TagFile f(b, "song.oga");
        std::vector<const ag4::TagInstance*> runs;
        for (const ag4::TagInstance& t : f.h.file->model.tags)
            if (t.type == ag4::TagType::FlacPictures) runs.push_back(&t);
        const auto add = [&](int64_t tag, const std::vector<std::string>& w, size_t at) {
            Bytes image = pictest::image(w.at(at + 2));
            image.resize(image.size() + std::stoul(w.at(at + 3)), std::byte{0});
            int64_t id = 0;
            REQUIRE(ag4_add_picture(f.h.file, tag, std::stoi(w.at(at)), w.at(at + 1).c_str(), reinterpret_cast<const uint8_t*>(image.data()), static_cast<int32_t>(image.size()), &id, nullptr) == AG4_OK);
        };
        for (const bool removals : {true, false}) {   // a new run is refused while the file holds one that stays
            int64_t fresh = 0;
            for (const std::string& change : split(c.changes, ',')) {
                const std::vector<std::string> w = split(change, ':');
                if (removals != w[0].starts_with("rm")) continue;
                if (w[0] == "rm") {
                    REQUIRE(ag4_remove_item(f.h.file, static_cast<int64_t>(runs.at(std::stoul(w[1]))->items.at(std::stoul(w[2])).id), nullptr) == AG4_OK);
                } else if (w[0] == "rmrun") {
                    REQUIRE(ag4_remove_tag(f.h.file, static_cast<int64_t>(runs.at(std::stoul(w[1]))->id), nullptr) == AG4_OK);
                } else if (w[0] == "add") {
                    add(static_cast<int64_t>(runs.at(std::stoul(w[1]))->id), w, 2);
                } else if (w[0] == "new") {
                    if (fresh == 0) fresh = add_tag(f.h, AG4_TAG_FLAC_PICTURES);
                    add(fresh, w, 1);
                } else {
                    REQUIRE(w[0] == "title");
                    REQUIRE(ag4_remove_tag_field(f.h.file, comment_of(f.h), AG4_FIELD_ARTIST, nullptr) == AG4_OK);
                    set_field(f.h, comment_of(f.h), AG4_FIELD_TITLE, std::string(std::stoul(w[1]), 'x'));
                }
            }
        }
        const Saved s = save_with(f.h);
        INFO(s.message);
        if (c.result == "AG4_UNSUPPORTED") {
            CHECK(s.status == AG4_UNSUPPORTED);
            CHECK(f.contents() == b);
            ++refused;
            continue;
        }
        REQUIRE(s.status == AG4_OK);
        CHECK(s.kind == AG4_SAVE_REBUILD);
        const Bytes now = f.contents();
        CHECK(now.size() == c.length);
        CHECK(ov::sha(now) == c.sha256);
        CHECK(sound(now) == sound(b));
        results[c.name] = now;
    }
    CHECK(results.size() == 36);
    CHECK(refused == 4);
}

TEST_CASE("ogg save: a new run of pictures in a FLAC stream: the messages, the refusals", "[ogg-write][api][picture]") {
    const Bytes& b = input("pic_two");
    const TagFile f(b, "song.oga");
    int64_t id = 0;
    CHECK(ag4_add_tag(f.h.file, AG4_TAG_FLAC_PICTURES, &id, nullptr) == AG4_UNSUPPORTED);   // there is one
    const TagFile vorbis(input("vorbis"), "song.ogg");
    CHECK(ag4_add_tag(vorbis.h.file, AG4_TAG_FLAC_PICTURES, &id, nullptr) == AG4_UNSUPPORTED);
    const int64_t run = tag_of(f.h, {AG4_TAG_FLAC_PICTURES});
    const int64_t added = add_picture(f.h, run, pictest::image("grey.png"));
    REQUIRE(ag4_remove_picture(f.h.file, added, nullptr) == AG4_OK);   // added and withdrawn: nothing
    REQUIRE(save_with(f.h).status == AG4_OK);
    CHECK(f.contents() == b);
    REQUIRE(ag4_remove_tag(f.h.file, tag_of(f.h, {AG4_TAG_FLAC_PICTURES}), nullptr) == AG4_OK);
    const Saved refused = save_with(f.h, {{AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY}});
    CHECK(refused.status == AG4_UNSUPPORTED);
    CHECK(f.contents() == b);
    const int64_t fresh = add_tag(f.h, AG4_TAG_FLAC_PICTURES);
    add_picture(f.h, fresh, pictest::image("grey.png"));
    REQUIRE(save_with(f.h).status == AG4_OK);
    CHECK(has(messages(f.h), "only in its Vorbis comment"));
    CHECK(pictest::read_pictures(f.h.file).size() == 1);
}

// A Speex comment has no magic: where its page is damaged, the packet behind it, which is sound, stood in its place and the removal wrote over it (found 2026-12-26 by
// ogg_write_roundtrip.py: mutagen, which does not mind the checksum, still read the comment).
TEST_CASE("ogg save: the packet behind a damaged Speex comment is not written over", "[ogg-write][api]") {
    Bytes b = input("speex");
    const ag4::OggPage comment = ov::pages_of(b).at(1);
    b.at(static_cast<size_t>(comment.offset) + 22) ^= std::byte{1};   // its checksum
    const TagFile f(b, "song.spx");
    REQUIRE(ag4_remove_tag(f.h.file, comment_of(f.h), nullptr) == AG4_OK);
    const Saved s = save_with(f.h);
    CHECK(s.status == AG4_UNSUPPORTED);
    CHECK(f.contents() == b);
}

// The mask of the speakers of a FLAC stream stands in its comment: a save that changes it is no damage (found by the review of step 9; in FLAC files since M4).
TEST_CASE("ogg save: the speaker mask in the comment of a FLAC stream, in Ogg and in a FLAC file", "[ogg-write][api]") {
    const bool ogg = GENERATE(true, false);
    INFO(ogg);
    namespace fb = testsupport::flacb;
    const TagFile f(ogg ? input("flac") : fb::stream_of(fb::audio(fb::StreamSpec{}), {fb::vorbis_comment("v", {"TITLE=a"})}), ogg ? "song.oga" : "song.flac");
    REQUIRE(ag4_set_item_text(f.h.file, comment_of(f.h), "WAVEFORMATEXTENSIBLE_CHANNEL_MASK", nullptr, nullptr, "0x0030", nullptr, nullptr) == AG4_OK);
    Saved s = save_with(f.h);
    INFO(s.message);
    CHECK(s.status == AG4_OK);
    REQUIRE(ag4_remove_tag(f.h.file, comment_of(f.h), nullptr) == AG4_OK);
    s = save_with(f.h);
    INFO(s.message);
    CHECK(s.status == AG4_OK);
}

TEST_CASE("ogg save: a cover of more than 16 MB, which only a FLAC block cannot hold", "[ogg-write][api][picture]") {
    Bytes cover = pictest::image("grey.png");
    cover.resize(16'800'000);
    const TagFile f(input("opus"), "song.opus");
    add_picture(f.h, comment_of(f.h), cover);
    const Saved s = save_with(f.h);
    INFO(s.message);
    REQUIRE(s.status == AG4_OK);
    CHECK(sound(f.contents()) == sound(input("opus")));
}

TEST_CASE("ogg save: a damaged comment takes no picture", "[ogg-write][api][picture]") {
    const TagFile f(input("damaged_fields"), "song.ogg");
    const Bytes cover = pictest::image("bilevel.png");
    int64_t id = 0;
    CHECK(ag4_add_picture(f.h.file, comment_of(f.h), AG4_PICTURE_FRONT_COVER, "", reinterpret_cast<const uint8_t*>(cover.data()), static_cast<int32_t>(cover.size()), &id, nullptr) ==
          AG4_UNSUPPORTED);
    CHECK_FALSE(pictest::has_changes(f.h.file));
}

TEST_CASE("ogg save: what is refused", "[ogg-write][api]") {
    const TagFile f(input("vorbis"), "song.ogg");
    int64_t id = 0;
    CHECK(ag4_add_tag(f.h.file, AG4_TAG_MP4_ILST, &id, nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_add_tag(f.h.file, AG4_TAG_RIFF_INFO, &id, nullptr) == AG4_UNSUPPORTED);
    set_field(f.h, comment_of(f.h), AG4_FIELD_TITLE, std::string(1000, 'x'));
    const Saved s = save_with(f.h, {{AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY}});
    CHECK(s.status == AG4_UNSUPPORTED);
    CHECK(has(s.message, "in place"));
    CHECK(f.contents() == input("vorbis"));
}
