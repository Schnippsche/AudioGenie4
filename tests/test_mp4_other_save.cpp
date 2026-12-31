// SPDX-License-Identifier: LGPL-2.1-or-later
// Writing the other metadata of MP4 files through the C API (step 8b, Tasks 6 and 7): the QuickTime user data, the 3GPP boxes, mdta and ID32.  The expected files are
// those of tools/check/mp4_reference.py (tests/data/mp4_write/vectors_8b.txt) or are put together by bytes here.
#include "catch2/catch_amalgamated.hpp"

#include "digest/hashes.hpp"
#include "session/file.hpp"
#include "support/mp4_vectors.hpp"
#include "support/tag_save.hpp"
#include "support/write_checks.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace {

namespace mv = testsupport::mp4v;
namespace mb = testsupport::mp4b;
using namespace tagsave;
using ag4::TagType;

const Bytes& input(const std::string& case_name) {   // the file of a case of vectors_8b.txt
    for (const mv::FileCase8b& c : mv::vectors_8b().files)
        if (c.name == case_name) return mv::vectors_8b().inputs.at(c.input);
    throw std::runtime_error("no case " + case_name);
}
std::string sha(const Bytes& b) {
    ag4::Sha256 h;
    h.update(b);
    std::string hex = mb::hex_of(h.finish());
    for (char& c : hex) c = c >= 'A' && c <= 'F' ? static_cast<char>(c - 'A' + 'a') : c;
    return hex;
}
bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
bool holds(const Bytes& file, const Bytes& part) { return std::search(file.begin(), file.end(), part.begin(), part.end()) != file.end(); }

struct Called {
    ag4_status status = AG4_OK;
    std::string message;
};
Called call(const std::function<ag4_status(ag4_error**)>& f) {
    ag4_error* e = nullptr;
    Called c;
    c.status = f(&e);
    if (e) c.message = message_of(e);
    return c;
}

// The path of the box that holds the tag, and where that box begins.
std::pair<std::string, uint64_t> holder_of(const Handle& h, const ag4::TagInstance& t) {
    std::string path;
    std::pair<std::string, uint64_t> found;
    const std::vector<ag4::LayoutNode>* level = &h.file->model.layout.children;
    for (bool down = true; down;) {
        down = false;
        for (const ag4::LayoutNode& n : *level)
            if (n.range.offset <= t.range.offset && t.range.offset < n.range.end() && !n.children.empty()) {
                path += (path.empty() ? "" : "/") + n.name;
                if (n.name == "udta" || n.name == "meta") found = {path, n.range.offset};
                level = &n.children;
                down = true;
                break;
            }
    }
    return found;
}

// The n-th tag of the type in the first box of this path; 0 without it.
int64_t find_tag(const Handle& h, TagType type, const std::string& path, size_t n = 0) {
    std::vector<std::pair<uint64_t, int64_t>> found;
    uint64_t holder = UINT64_MAX;
    for (const ag4::TagInstance& t : h.file->model.tags) {
        if (t.type != type) continue;
        const auto [at, start] = holder_of(h, t);
        if (at != path || start > holder) continue;
        if (start < holder) found.clear();
        holder = start;
        found.emplace_back(t.range.offset, static_cast<int64_t>(t.id));
    }
    std::sort(found.begin(), found.end());
    return n < found.size() ? found[n].second : 0;
}

TagType type_of(const std::string& kind) { return kind == "udta" ? TagType::Mp4Udta : kind == "3gpp" ? TagType::Asset3gpp : kind == "mdta" ? TagType::Mp4Mdta : TagType::Mp4Ilst; }

const ag4::TagInstance& tag(const Handle& h, int64_t id) {
    for (const ag4::TagInstance& t : h.file->model.tags)
        if (static_cast<int64_t>(t.id) == id) return t;
    throw std::runtime_error("no tag " + std::to_string(id));
}
// "key=text" of every item, with "/language" behind the key where there is one.
std::vector<std::string> items(const Handle& h, int64_t id) {
    std::vector<std::string> out;
    for (const ag4::Item& i : tag(h, id).items) out.push_back(i.key + (i.language.empty() ? "" : "/" + i.language) + "=" + (i.texts.empty() ? "" : i.texts.front()));
    return out;
}
using Strings = std::vector<std::string>;

int64_t add(const Handle& h, int32_t type) {
    int64_t id = 0;
    const Called c = call([&](ag4_error** e) { return ag4_add_tag(h.file, type, &id, e); });
    INFO(c.message);
    REQUIRE(c.status == AG4_OK);
    return id;
}
Called refused_add(const Handle& h, int32_t type) {
    int64_t id = 0;
    return call([&](ag4_error** e) { return ag4_add_tag(h.file, type, &id, e); });
}
void set_field(const Handle& h, int64_t id, int32_t field, const std::string& value) {
    const Called c = call([&](ag4_error** e) { return ag4_set_tag_field(h.file, id, field, value.c_str(), e); });
    INFO(c.message);
    REQUIRE(c.status == AG4_OK);
}
Called set_text(const Handle& h, int64_t id, const std::string& key, const std::string& value, const char* language = nullptr, int64_t* item = nullptr) {
    return call([&](ag4_error** e) { return ag4_set_item_text(h.file, id, key.c_str(), nullptr, language, value.c_str(), item, e); });
}
Called set_bytes(const Handle& h, int64_t id, const std::string& key, const Bytes& value, int64_t* item = nullptr) {
    return call([&](ag4_error** e) { return ag4_set_item_bytes(h.file, id, key.c_str(), nullptr, reinterpret_cast<const uint8_t*>(value.data()), static_cast<int32_t>(value.size()), item, e); });
}
Called add_picture(const Handle& h, int64_t id, int32_t type, const Bytes& image, const char* description = nullptr, int64_t* picture = nullptr) {
    return call([&](ag4_error** e) { return ag4_add_picture(h.file, id, type, description, reinterpret_cast<const uint8_t*>(image.data()), static_cast<int32_t>(image.size()), picture, e); });
}
void saved(const Handle& h, int32_t strategy = 0) {
    const Called c = call([&](ag4_error** e) {
        ag4_config* config = nullptr;
        ag4_call_options options{};
        options.struct_size = sizeof options;
        if (strategy != 0) {
            REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
            REQUIRE(ag4_config_set_int(config, AG4_OPT_WRITE, strategy, nullptr) == AG4_OK);
            options.config = config;
        }
        const ag4_status s = ag4_save_changes(h.file, strategy != 0 ? &options : nullptr, nullptr, e);
        ag4_config_free(config);
        return s;
    });
    INFO(messages(h) << " " << c.message);
    REQUIRE(AG4_SUCCEEDED(c.status));
}

ag4_status run_calls(const Handle& h, const std::string& kind, int64_t id, const std::vector<mv::Call>& calls, std::string& message) {
    std::vector<int64_t> ranks;
    for (const ag4::TagInstance& t : h.file->model.tags)
        if (static_cast<int64_t>(t.id) == id)
            for (const ag4::Item& i : t.items) ranks.push_back(static_cast<int64_t>(i.id));
    for (const mv::Call& c : calls) {
        int64_t item = 0;
        const Called r = call([&](ag4_error** e) -> ag4_status {
            if (c.op == "add") return ag4_add_tag(h.file, static_cast<int32_t>(type_of(kind)), &id, e);
            if (c.op == "remove") return ag4_remove_tag(h.file, id, e);
            if (c.op == "field") return c.text ? ag4_set_tag_field(h.file, id, c.field, c.text->c_str(), e) : ag4_remove_tag_field(h.file, id, c.field, e);
            if (c.op == "set") return ag4_set_item_text(h.file, id, c.key.c_str(), nullptr, c.language.empty() ? nullptr : c.language.c_str(), c.text->c_str(), &item, e);
            if (c.op == "set_bytes") return ag4_set_item_bytes(h.file, id, c.key.c_str(), nullptr, reinterpret_cast<const uint8_t*>(c.bytes.data()), static_cast<int32_t>(c.bytes.size()), &item, e);
            if (c.op == "append") return ag4_append_item_text(h.file, ranks.at(c.index), c.text->c_str(), e);
            if (c.op == "replace") return ag4_replace_item_text(h.file, ranks.at(c.index), c.text->c_str(), e);
            if (c.op == "remove_item") return ag4_remove_item(h.file, ranks.at(c.index), e);
            return ag4_add_picture(h.file, id, c.picture, c.description.empty() ? nullptr : c.description.c_str(), reinterpret_cast<const uint8_t*>(c.bytes.data()), static_cast<int32_t>(c.bytes.size()), &item, e);
        });
        if (item != 0 && std::find(ranks.begin(), ranks.end(), item) == ranks.end()) ranks.push_back(item);
        message = r.message;
        if (r.status != AG4_OK) return r.status;
    }
    return AG4_OK;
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

const std::map<std::string, std::string> kTexts = {{"info:3gpp-brand", "3GPP brand"},
                                                   {"info:mdta-not-quicktime", "is no QuickTime movie"},
                                                   {"info:empty-not-written", "were not written"},
                                                   {"info:ilst-in-quicktime", "some QuickTime programs do not look"},
                                                   {"info:fragment-index-wrong", "the index of the fragments (tfra or sidx) was wrong before and stays so"},
                                                   {"info:streaming-manifest", "a streaming manifest that names byte ranges of this file has to be made again"}};

const Bytes kJpeg = mv::unhex("ffd8ffe000104a46494600010100000100010000ffc0000b080010001001011100ffd9");
const Bytes kPng = mb::cat({mv::unhex("89504e470d0a1a0a0000000d49484452"), mb::u32(16), mb::u32(16), mv::unhex("0802000000")});

constexpr const char* kTitle = "com.apple.quicktime.title";
const std::string kNam = "\xC2\xA9" "nam", kCmt = "\xC2\xA9" "cmt", kXyz = "\xC2\xA9" "xyz";

mb::MovieSpec song() {   // an M4A with sound and no metadata, `moov` in front of `mdat`
    mb::MovieSpec m;
    const mb::tracks::Aac sound;   // a name: gcc 13 warns about the temporary
    m.tracks = {mb::tracks::aac(sound)};
    return m;
}
Bytes with(const Bytes& moov_extra, const Bytes& file_extra = {}) {
    mb::MovieSpec m = song();
    m.moov_extra = mb::raw(moov_extra);
    m.file_extra = mb::raw(file_extra);
    return mb::file_of(m).bytes;
}
Bytes id32(std::string_view language, const Bytes& id3) { return mb::id32_box(language, id3, {}).bytes; }
Bytes id32_meta(const std::vector<Bytes>& boxes) {
    std::vector<mb::Part> parts;
    for (const Bytes& b : boxes) parts.push_back(mb::raw(b));
    return mb::id32_meta(parts).bytes;
}
int64_t id32_of(const Handle& h, size_t n = 0) { return find_tag(h, TagType::Id3v2InContainer, "moov/meta", n); }

}  // namespace

TEST_CASE("mp4 other save: every file case of the reference through the calls per tag", "[mp4-write][api]") {
    size_t files = 0, refused = 0;
    for (const mv::Vectors8b* v : {&mv::vectors_8b(), &mv::vectors_8c()})
    for (const mv::FileCase8b& c : v->files) {
        if (c.tags.empty()) continue;   // a case of the layout alone
        // user data outside `moov`: the reader lists no tag there, so the C API has no ID for them
        if (std::any_of(c.tags.begin(), c.tags.end(), [](const mv::TagCalls& t) { return t.where.starts_with("udta#"); })) continue;
        INFO(c.name);
        const Bytes& b = v->inputs.at(c.input);
        const TagFile f(b, "song.mov");
        // the calls of a tag of the file need its ID before a removal: all of them first
        std::vector<int64_t> ids;
        bool named = true;
        for (const mv::TagCalls& t : c.tags) {
            const size_t hash = t.where.find('#');
            ids.push_back(t.where == "new" ? 0 : find_tag(f.h, type_of(t.kind), t.where.substr(0, hash), std::stoul(t.where.substr(hash + 1))));
            if (t.kind == "ilst" && ids.back() == 0 && t.where != "new") ids.back() = add(f.h, AG4_TAG_MP4_ILST);   // a list without an item is no tag: a new one takes its place
            named = named && (t.where == "new" || ids.back() != 0);
        }
        REQUIRE(named);
        ag4_status s = AG4_OK;
        std::string message;
        for (size_t i = 0; i < c.tags.size() && s == AG4_OK; ++i) s = run_calls(f.h, c.tags[i].kind, ids[i], c.tags[i].calls, message);
        ag4_save_report report{};
        report.struct_size = sizeof report;
        const Options o({{AG4_OPT_PADDING_ID3V2, 0}, {AG4_OPT_PADDING_FLAC, 0}, {AG4_OPT_PADDING_ASF, 0}, {AG4_OPT_PADDING_OPUS_TAGS, 0}, {AG4_OPT_PADDING_RIFF, 0},
                         {AG4_OPT_PADDING_MP4, std::min(c.padding, c.max_padding)}, {AG4_OPT_MAX_PADDING, c.max_padding}});
        if (s == AG4_OK) {
            const Called done = call([&](ag4_error** e) { return ag4_save_changes(f.h.file, &o.call, &report, e); });
            s = done.status;
            message = done.message;
        }
        INFO(message);
        if (c.result.starts_with("AG4_")) {
            // samples that lie nowhere: the reader refuses the exact range of the sound before a layout is made
            CHECK(s == (c.name.starts_with("run_outside") ? AG4_INVALID_STRUCTURE : mv::status_named(c.result)));
            CHECK((f.contents() == b));
            ++refused;
            continue;
        }
        CHECK(AG4_SUCCEEDED(s));
        if (!AG4_SUCCEEDED(s)) continue;
        ++files;
        const Bytes now = f.contents();
        CHECK(now.size() == c.length);
        CHECK(sha(now) == c.sha256);
        if (now != b) CHECK(report.strategy == (c.result == "in-place" ? AG4_SAVE_IN_PLACE : AG4_SAVE_REBUILD));
        const std::string told = messages(f.h);
        INFO(told);
        for (const auto& [code, text] : kTexts) CHECK(has(told, text) == (std::find(c.messages.begin(), c.messages.end(), code) != c.messages.end()));
        const TagFile again(now, "again.mov");
        CHECK(again.h.file->model.tags.size() == f.h.file->model.tags.size());
    }
    CHECK(files > 250);
    CHECK(refused > 0);
}

// ---- ID32 (Task 6)

TEST_CASE("mp4 other save: ID32 takes every call of an ID3v2 tag", "[mp4-write][id32]") {
    const Bytes english = mb::id3v2_text_tag({{"TIT2", "Title"}, {"TPE1", "Artist"}}), german = mb::id3v2_text_tag({{"TIT2", "Titel"}});
    const Bytes b = with(id32_meta({id32("eng", english), id32("deu", german)}));
    const TagFile f(b, "song.m4a");
    const int64_t id = id32_of(f.h);
    REQUIRE(id != 0);
    set_field(f.h, id, AG4_FIELD_TITLE, "Another title");
    CHECK(set_text(f.h, id, "COMM", "A comment", "eng").status == AG4_OK);
    int64_t picture = 0;
    CHECK(add_picture(f.h, id, AG4_PICTURE_FRONT_COVER, kJpeg, "Cover", &picture).status == AG4_OK);
    saved(f.h);
    const int64_t now = id32_of(f.h);
    CHECK(tag_field(f.h, now, AG4_FIELD_TITLE) == "Another title");
    CHECK(tag_field(f.h, now, AG4_FIELD_ARTIST) == "Artist");
    CHECK(tag_field(f.h, now, AG4_FIELD_COMMENT) == "A comment");
    CHECK(f.h.file->model.pictures.size() == 1);
    CHECK(tag(f.h, now).version_major == 3);
    CHECK(holds(f.contents(), id32("deu", german)));   // the other box byte for byte
    // the box is a full box with its language, and the tag fills it: no padding, no footer
    const ag4::TagInstance& t = tag(f.h, now);
    const Bytes file = f.contents();
    const auto at = [&](uint64_t offset, uint64_t length) { return Bytes(file.begin() + static_cast<std::ptrdiff_t>(offset), file.begin() + static_cast<std::ptrdiff_t>(offset + length)); };
    const Bytes tag_bytes = at(t.range.offset, t.range.length);
    CHECK(holds(file, id32("eng", tag_bytes)));

    REQUIRE(ag4_remove_tag(f.h.file, now, nullptr) == AG4_OK);
    saved(f.h);
    REQUIRE(id32_of(f.h) != 0);
    CHECK(items(f.h, id32_of(f.h)) == Strings{"TIT2=Titel"});
    CHECK(id32_of(f.h, 1) == 0);
    // the last frame gone: the box goes too (N2)
    REQUIRE(ag4_remove_item(f.h.file, static_cast<int64_t>(tag(f.h, id32_of(f.h)).items.front().id), nullptr) == AG4_OK);
    saved(f.h);
    CHECK(has(messages(f.h), "holds no frame after the changes"));
    CHECK(id32_of(f.h) == 0);
    // and the `meta` of that handler takes a new one
    set_field(f.h, add(f.h, AG4_TAG_ID3V2_IN_CONTAINER), AG4_FIELD_TITLE, "Again");
    saved(f.h);
    CHECK(tag_field(f.h, id32_of(f.h), AG4_FIELD_TITLE) == "Again");
}

TEST_CASE("mp4 other save: ID32 at file level, unchanged, of version 2.2, with bytes behind the tag", "[mp4-write][id32]") {
    {
        const Bytes b = with({}, id32_meta({id32("eng", mb::id3v2_text_tag({{"TIT2", "Title"}}))}));
        const TagFile f(b, "song.m4a");
        const int64_t id = find_tag(f.h, TagType::Id3v2InContainer, "meta");
        REQUIRE(id != 0);
        REQUIRE(ag4_remove_tag_field(f.h.file, id, AG4_FIELD_ALBUM, nullptr) == AG4_OK);   // which it does not hold
        saved(f.h);
        CHECK((f.contents() == b));
        set_field(f.h, find_tag(f.h, TagType::Id3v2InContainer, "meta"), AG4_FIELD_TITLE, "A title that is longer");
        saved(f.h);
        CHECK(tag_field(f.h, find_tag(f.h, TagType::Id3v2InContainer, "meta"), AG4_FIELD_TITLE) == "A title that is longer");
    }
    for (const int version : {3, 4}) {   // S33: 2.2 becomes the configured version
        INFO(version);
        const Bytes old = mb::cat({mb::text("ID3"), mv::unhex("0200000000000a"), mb::text("TT2"), mv::unhex("00000400"), mb::text("Old")});
        const TagFile f(with(id32_meta({id32("fra", old)})), "song.m4a");
        REQUIRE(id32_of(f.h) != 0);
        REQUIRE(tag_field(f.h, id32_of(f.h), AG4_FIELD_TITLE) == "Old");
        set_field(f.h, id32_of(f.h), AG4_FIELD_ARTIST, "Artist");
        const Options o({{AG4_OPT_ID3V2_VERSION, version}});
        REQUIRE(AG4_SUCCEEDED(ag4_save_changes(f.h.file, &o.call, nullptr, nullptr)));
        CHECK(tag(f.h, id32_of(f.h)).version_major == static_cast<uint32_t>(version));
        CHECK(tag_field(f.h, id32_of(f.h), AG4_FIELD_TITLE) == "Old");
        CHECK(tag_field(f.h, id32_of(f.h), AG4_FIELD_ARTIST) == "Artist");
        CHECK(holds(f.contents(), mb::cat({mb::text("ID32"), mb::u32(0), mb::u16(mb::pack_language("fra")), mb::text("ID3")})));
    }
    {
        const TagFile f(with(id32_meta({id32("eng", mb::cat({mb::id3v2_text_tag({{"TIT2", "Title"}}), mb::text("rest")}))})), "song.m4a");
        set_field(f.h, id32_of(f.h), AG4_FIELD_TITLE, "New");
        saved(f.h);
        CHECK(has(messages(f.h), "the ID32 box holds 4 bytes behind its tag"));
        CHECK_FALSE(holds(f.contents(), mb::text("rest")));
    }
}

TEST_CASE("mp4 other save: a new ID32 and its refusals", "[mp4-write][id32]") {
    for (const int version : {3, 4}) {
        INFO(version);
        ag4_config* config = nullptr;
        REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
        REQUIRE(ag4_config_set_int(config, AG4_OPT_ID3V2_VERSION, version, nullptr) == AG4_OK);
        ag4_call_options open{};
        open.struct_size = sizeof open;
        open.config = config;
        const testsupport::TempDir dir;
        const std::filesystem::path path = dir.path() / "song.m4a";
        testsupport::write_file(path, with({}));
        Handle h;
        REQUIRE(ag4_open(testsupport::utf8(path).c_str(), &open, &h.file, nullptr) == AG4_OK);
        ag4_config_free(config);
        set_field(h, add(h, AG4_TAG_ID3V2_IN_CONTAINER), AG4_FIELD_TITLE, "New");
        saved(h);
        REQUIRE(id32_of(h) != 0);
        CHECK(tag(h, id32_of(h)).version_major == static_cast<uint32_t>(version));
        CHECK(holds(testsupport::read_file(path), mb::cat({mb::text("ID32"), mb::u32(0), mb::u16(mb::pack_language("und")), mb::text("ID3")})));
    }
    {   // a new one without a frame is none
        const Bytes b = with({});
        const TagFile f(b, "song.m4a");
        add(f.h, AG4_TAG_ID3V2_IN_CONTAINER);
        saved(f.h);
        CHECK((f.contents() == b));
        CHECK(has(messages(f.h), "holds no frame: it was not written"));
    }
    {   // beside one that stays, a second new one; removed in the set: the new one takes its place
        const Bytes other = id32("deu", mb::id3v2_text_tag({{"TIT2", "Titel"}}));
        const TagFile f(with(id32_meta({id32("eng", mb::id3v2_text_tag({{"TIT2", "Title"}})), other})), "song.m4a");
        CHECK(refused_add(f.h, AG4_TAG_ID3V2_IN_CONTAINER).status == AG4_UNSUPPORTED);
        REQUIRE(ag4_remove_tag(f.h.file, id32_of(f.h, 0), nullptr) == AG4_OK);
        CHECK(refused_add(f.h, AG4_TAG_ID3V2_IN_CONTAINER).status == AG4_UNSUPPORTED);
        REQUIRE(ag4_remove_tag(f.h.file, id32_of(f.h, 1), nullptr) == AG4_OK);
        const int64_t id = add(f.h, AG4_TAG_ID3V2_IN_CONTAINER);
        CHECK(refused_add(f.h, AG4_TAG_ID3V2_IN_CONTAINER).status == AG4_UNSUPPORTED);
        set_field(f.h, id, AG4_FIELD_TITLE, "Both in one");
        saved(f.h);
        CHECK(items(f.h, id32_of(f.h)) == Strings{"TIT2=Both in one"});
        CHECK(id32_of(f.h, 1) == 0);
        CHECK_FALSE(holds(f.contents(), other));
    }
    {   // the tag in front of the boxes is another one
        const TagFile f(with({}), "song.m4a");
        set_field(f.h, add(f.h, AG4_TAG_ID3V2_IN_CONTAINER), AG4_FIELD_TITLE, "inside");
        set_field(f.h, add(f.h, AG4_TAG_ID3V2_4), AG4_FIELD_TITLE, "in front");
        saved(f.h);
        CHECK(tag_field(f.h, id32_of(f.h), AG4_FIELD_TITLE) == "inside");
        CHECK(tag_field(f.h, id3v2_of(f.h), AG4_FIELD_TITLE) == "in front");
    }
}

// ---- the calls (Task 7)

TEST_CASE("mp4 other save: a tag that ends in a box of a wrong size can be removed", "[mp4-write][api][damaged]") {
    const auto sized = [](uint32_t size, const char* tail) { return mb::cat({mb::u32(size), mv::unhex(tail)}); };
    const char *nam = "a96e616d000955c44f6c64207469746c65", *titl = "7469746c0000000015c74f6c6400";
    const uint32_t size = GENERATE(0u, 1u, 500u);
    const bool alone = GENERATE(true, false), qt = GENERATE(true, false), renew = GENERATE(true, false);
    CAPTURE(size, alone, qt, renew);
    const TagType type = qt ? TagType::Mp4Udta : TagType::Asset3gpp;
    const Bytes good = alone ? Bytes{} : qt ? sized(21, nam) : sized(18, titl);
    const Bytes other = mb::box("name", mb::text("x"));   // stays
    const Bytes b = with(mb::box("udta", mb::cat({other, good, sized(size, qt ? nam : titl)})));
    const TagFile f(b, "song.mov");
    const int64_t id = find_tag(f.h, type, "moov/udta");
    REQUIRE(id != 0);
    CHECK(set_text(f.h, id, qt ? kNam : "titl", "x").status == AG4_UNSUPPORTED);
    REQUIRE(ag4_remove_tag(f.h.file, id, nullptr) == AG4_OK);
    if (renew) {
        const int64_t fresh = add(f.h, static_cast<int32_t>(type));
        REQUIRE(set_text(f.h, fresh, qt ? kNam : "titl", "Renewed").status == AG4_OK);
    }
    saved(f.h);
    const TagFile again(f.contents(), "again.mov");
    const int64_t left = find_tag(again.h, type, "moov/udta");
    CHECK((left != 0) == renew);
    for (const ag4::TagInstance& t : again.h.file->model.tags) {
        CHECK_FALSE(t.damaged);
        REQUIRE(t.items.size() == 1);
        CHECK(t.items[0].texts == std::vector<std::string>{"Renewed"});
    }
    CHECK(has(std::string(reinterpret_cast<const char*>(f.contents().data()), f.contents().size()), "name"));
}

namespace {

// The tags as "kind:items", "!" behind a damaged one.
std::vector<std::string> kinds_of(const Bytes& b) {
    const TagFile f(b, "again.mov");
    std::vector<std::string> out;
    for (const ag4::TagInstance& t : f.h.file->model.tags)
        out.push_back((t.type == TagType::Mp4Udta ? "udta:" : t.type == TagType::Asset3gpp ? "3gpp:" : t.type == TagType::Mp4Mdta ? "mdta:" : t.type == TagType::Mp4Ilst ? "ilst:" : "other:") + std::to_string(t.items.size()) +
                      (t.damaged ? "!" : ""));
    return out;
}
Bytes record_box(const char* key, const std::string& text) {
    return mb::cat({mb::u32(static_cast<uint32_t>(12 + text.size())), mv::unhex("a9"), mb::text(key), mb::u16(static_cast<uint16_t>(text.size())), mb::u16(0x55C4), mb::text(text)});
}
Bytes asset_box(const char* key, const std::string& text) { return mb::cat({mb::u32(static_cast<uint32_t>(15 + text.size())), mb::text(key), mb::u32(0), mb::u16(0x55C4), mb::text(text), Bytes(1)}); }
const Bytes kDamagedCmt = mb::cat({mb::u32(5000), mv::unhex("a9636d74"), mb::text("01234567")});   // a (c)cmt that runs past its parent
Bytes with_udta(const std::vector<Bytes>& boxes) { return with(mb::box("udta", mb::cat(boxes))); }

}  // namespace

TEST_CASE("mp4 other save: a healthy run and a damaged one never come to touch", "[mp4-write][api][damaged]") {
    const std::string title = "Old title";
    const Bytes names = mb::cat({record_box("nam", title), record_box("ART", "Someone")});
    SECTION("the new run would fill the room between them exactly") {
        const TagFile f(with_udta({names, mb::box("free", Bytes(32)), kDamagedCmt}), "song.mov");
        REQUIRE(kinds_of(f.contents()) == Strings{"udta:2", "udta:0!"});
        REQUIRE(set_text(f.h, find_tag(f.h, TagType::Mp4Udta, "moov/udta", 0), kNam, title + std::string(40, 'z')).status == AG4_OK);
        saved(f.h);
        CHECK(kinds_of(f.contents()) == Strings{"udta:2", "udta:0!"});
    }
    SECTION("what stands between them goes") {
        for (const int32_t strategy : {0, static_cast<int32_t>(AG4_WRITE_ALWAYS_REBUILD)}) {
            const TagFile f(with_udta({names, asset_box("titl", "T"), kDamagedCmt}), "song.mov");
            REQUIRE(ag4_remove_tag(f.h.file, find_tag(f.h, TagType::Asset3gpp, "moov/udta"), nullptr) == AG4_OK);
            saved(f.h, strategy);
            CHECK(kinds_of(f.contents()) == Strings{"udta:2", "udta:0!"});
        }
    }
    SECTION("a new tag goes in front of the damaged run, not into it") {
        for (const bool room : {false, true}) {
            const TagFile f(room ? with_udta({mb::box("free", Bytes(100)), names, kDamagedCmt}) : with_udta({names, kDamagedCmt}), "song.mov");
            REQUIRE(kinds_of(f.contents()) == Strings{"udta:2!"});
            REQUIRE(set_text(f.h, add(f.h, AG4_TAG_3GPP_ASSET), "titl", "New").status == AG4_OK);
            saved(f.h);
            CHECK(kinds_of(f.contents()) == Strings{"3gpp:1", "udta:2!"});
        }
    }
    SECTION("the damaged run goes and a tag of another kind comes, in one save") {
        for (const int32_t strategy : {0, static_cast<int32_t>(AG4_WRITE_ALWAYS_REBUILD)})
            for (const bool alone : {false, true})
                for (const int32_t type : {static_cast<int32_t>(AG4_TAG_3GPP_ASSET), static_cast<int32_t>(AG4_TAG_MP4_ILST)}) {
                    CAPTURE(strategy, alone, type);
                    const TagFile f(alone ? with_udta({kDamagedCmt}) : with_udta({names, kDamagedCmt}), "song.mov");
                    REQUIRE(ag4_remove_tag(f.h.file, find_tag(f.h, TagType::Mp4Udta, "moov/udta"), nullptr) == AG4_OK);
                    REQUIRE(set_text(f.h, add(f.h, type), type == AG4_TAG_3GPP_ASSET ? "titl" : kNam, "New").status == AG4_OK);
                    saved(f.h, strategy);
                    CHECK(kinds_of(f.contents()) == Strings{type == AG4_TAG_3GPP_ASSET ? "3gpp:1" : "ilst:1"});
                }
    }
}

TEST_CASE("mp4 other save: a meta that holds nothing any more gives its place to another kind", "[mp4-write][api]") {
    struct Kind {
        int32_t type;
        std::string key, shown;
    };
    const Kind mdta{AG4_TAG_MP4_MDTA, "title", "mdta:1"}, id32_kind{AG4_TAG_ID3V2_IN_CONTAINER, "TIT2", "other:1"}, list{AG4_TAG_MP4_ILST, kNam, "ilst:1"};
    const Bytes meta = mb::mdta_meta({{"mdta", kTitle}}, {mb::mdta_item(1, kTitle, {mb::data_atom(1, mb::text("Old"))}, {})}).bytes;
    const Bytes id_meta = id32_meta({id32("eng", mv::unhex("494433040000000000105449543200000006000003" "4f6c6421" "00"))});
    const auto check = [&](const Bytes& file, const char* where, TagType old, const Kind& next) {
        for (const bool one_save : {false, true})
            for (const int32_t strategy : {0, static_cast<int32_t>(AG4_WRITE_ALWAYS_REBUILD)}) {
                CAPTURE(where, next.type, one_save, strategy);
                const TagFile f(file, "song.mov");
                const int64_t id = find_tag(f.h, old, where);
                REQUIRE(id != 0);
                REQUIRE(ag4_remove_tag(f.h.file, id, nullptr) == AG4_OK);
                if (!one_save) saved(f.h, strategy);
                REQUIRE(set_text(f.h, add(f.h, next.type), next.key.c_str(), "New").status == AG4_OK);
                saved(f.h, strategy);
                CHECK(kinds_of(f.contents()) == Strings{next.shown});
            }
    };
    check(with(meta), "moov/meta", TagType::Mp4Mdta, id32_kind);
    check(with(id_meta), "moov/meta", TagType::Id3v2InContainer, mdta);
    check(with_udta({meta}), "moov/udta/meta", TagType::Mp4Mdta, list);
    SECTION("what is not known in it stays, and the tag is refused") {
        for (const bool held : {false, true}) {
            const Bytes other = mb::box("meta", mb::cat({mb::u32(0), mb::box("hdlr", mb::cat({mb::u32(0), mb::u32(0), mb::text("mp7t"), Bytes(13)})), held ? mb::box("xml ", mb::cat({mb::u32(0), mb::text("<a/>")})) : Bytes()}));
            const TagFile f(with(other), "song.mov");
            int64_t id = 0;
            CHECK(ag4_add_tag(f.h.file, AG4_TAG_MP4_MDTA, &id, nullptr) == (held ? AG4_UNSUPPORTED : AG4_OK));
        }
    }
    SECTION("one place is given once") {
        const TagFile f(with(meta), "song.mov");
        REQUIRE(ag4_remove_tag(f.h.file, find_tag(f.h, TagType::Mp4Mdta, "moov/meta"), nullptr) == AG4_OK);
        REQUIRE(set_text(f.h, add(f.h, AG4_TAG_ID3V2_IN_CONTAINER), "TIT2", "New").status == AG4_OK);
        int64_t id = 0;
        CHECK(ag4_add_tag(f.h.file, AG4_TAG_MP4_MDTA, &id, nullptr) == AG4_UNSUPPORTED);
        saved(f.h);
        CHECK(kinds_of(f.contents()) == Strings{"other:1"});
    }
    SECTION("the emptied meta of udta takes the new list, and new mdta metadata go to moov") {
        const TagFile f(with_udta({meta}), "song.mov");
        REQUIRE(ag4_remove_tag(f.h.file, find_tag(f.h, TagType::Mp4Mdta, "moov/udta/meta"), nullptr) == AG4_OK);
        saved(f.h);
        REQUIRE(set_text(f.h, add(f.h, AG4_TAG_MP4_MDTA), "title", "New").status == AG4_OK);
        REQUIRE(set_text(f.h, add(f.h, AG4_TAG_MP4_ILST), kNam, "New").status == AG4_OK);
        saved(f.h);
        CHECK(kinds_of(f.contents()) == Strings{"ilst:1", "mdta:1"});
    }
}

TEST_CASE("mp4 other save: a picture the mdta metadata cannot take is refused at the call", "[mp4-write][api]") {
    // an item without a key takes the place the new key would get
    const TagFile f(with(mb::mdta_meta({{"mdta", kTitle}}, {mb::mdta_item(1, kTitle, {mb::data_atom(1, mb::text("Old"))}, {}), mb::mdta_item(2, "#2", {mb::data_atom(1, mb::text("Keyless"))}, {})}).bytes), "song.mov");
    const int64_t id = find_tag(f.h, TagType::Mp4Mdta, "moov/meta");
    REQUIRE(id != 0);
    CHECK(add_picture(f.h, id, AG4_PICTURE_FRONT_COVER, kPng).status == AG4_UNSUPPORTED);
    CHECK(ag4::pictures_after_changes(*f.h.file) == 0);
    REQUIRE(ag4_remove_item(f.h.file, static_cast<int64_t>(f.h.file->model.tags[0].items.at(1).id), nullptr) == AG4_OK);   // the advice of the message
    CHECK(add_picture(f.h, id, AG4_PICTURE_FRONT_COVER, kPng).status == AG4_OK);
    saved(f.h);
}

TEST_CASE("mp4 other save: a damaged ID32 takes no change at the call and can be removed", "[mp4-write][id32][damaged]") {
    const TagFile f(with(id32_meta({id32("eng", mb::text("no tag at all"))})), "song.mov");
    const int64_t id = id32_of(f.h);
    REQUIRE(id != 0);
    const std::string title = "x";
    CHECK(ag4_set_tag_field(f.h.file, id, AG4_FIELD_TITLE, title.c_str(), nullptr) == AG4_UNSUPPORTED);
    CHECK(ag4_remove_tag_field(f.h.file, id, AG4_FIELD_TITLE, nullptr) == AG4_UNSUPPORTED);
    CHECK(set_text(f.h, id, "TIT2", "x").status == AG4_UNSUPPORTED);
    CHECK(set_bytes(f.h, id, "TIT2", mb::cat({Bytes(1), mb::text("x")})).status == AG4_UNSUPPORTED);
    CHECK(ag4_remove_tag(f.h.file, id, nullptr) == AG4_OK);
    saved(f.h);
}

TEST_CASE("mp4 other save: bytes replace a 3GPP box without a language that is not read", "[mp4-write][api]") {
    const Bytes unread = mb::cat({mb::u32(13), mb::text("urat"), mv::unhex("0100000005")});   // version 1
    const TagFile f(with_udta({asset_box("titl", "T"), unread}), "song.3gp");
    REQUIRE(set_bytes(f.h, find_tag(f.h, TagType::Asset3gpp, "moov/udta"), "urat", mv::unhex("00000007")).status == AG4_OK);
    saved(f.h);
    CHECK(kinds_of(f.contents()) == Strings{"3gpp:2"});
}

TEST_CASE("mp4 other save: a box without a record stays when the last item goes", "[mp4-write][api]") {
    const Bytes empty = mb::cat({mb::u32(8), mv::unhex("a9646179")});
    const TagFile f(with_udta({record_box("nam", "a"), empty}), "song.mov");
    const int64_t id = find_tag(f.h, TagType::Mp4Udta, "moov/udta");
    REQUIRE(ag4_remove_item(f.h.file, static_cast<int64_t>(f.h.file->model.tags[0].items.at(0).id), nullptr) == AG4_OK);
    REQUIRE(id != 0);
    saved(f.h);
    const Bytes now = f.contents();
    CHECK(std::search(now.begin(), now.end(), empty.begin(), empty.end()) != now.end());
    CHECK(kinds_of(now).empty());
}

TEST_CASE("mp4 other save: an mdta item set and removed again leaves the file as it is", "[mp4-write][api]") {
    const Bytes b = with(mb::mdta_meta({{"mdta", kTitle}}, {mb::mdta_item(1, kTitle, {mb::data_atom(1, mb::text("Old"))}, {})}).bytes);
    const TagFile f(b, "song.mov");
    int64_t item = 0;
    REQUIRE(set_text(f.h, find_tag(f.h, TagType::Mp4Mdta, "moov/meta"), "com.example.new", "x", nullptr, &item).status == AG4_OK);
    REQUIRE(ag4_remove_item(f.h.file, item, nullptr) == AG4_OK);
    saved(f.h);
    CHECK((f.contents() == b));
}

TEST_CASE("mp4 other save: the calls on user data, with the IDs before and after the save", "[mp4-write][api]") {
    const Bytes b = with(mb::udta({mb::qt_text_item(mb::cc("nam"), {mb::qt_string_iso("eng", "Title"), mb::qt_string_iso("deu", "Titel")}),
                                   mb::qt_text_item(mb::cc("cmt"), {mb::qt_string_iso("eng", "Comment")})}).bytes);
    const TagFile f(b, "song.mov");
    const int64_t id = find_tag(f.h, TagType::Mp4Udta, "moov/udta");
    REQUIRE(items(f.h, id) == Strings{kNam + "/eng=Title", kNam + "/deu=Titel", kCmt + "/eng=Comment"});
    const auto item = [&](size_t n) { return static_cast<int64_t>(tag(f.h, id).items[n].id); };
    int64_t first = 0, german = 0, fresh = 0, again = 0;
    CHECK(set_text(f.h, id, kNam, "One", nullptr, &first).status == AG4_OK);
    CHECK(first == item(0));                                                           // without a language: the first record
    CHECK(set_text(f.h, id, "0xA96E616D", "Zwei", "deu", &german).status == AG4_OK);   // the other way to write the key
    CHECK(german == item(1));
    CHECK(set_text(f.h, id, kNam, "Trois", "fra", &fresh).status == AG4_OK);
    CHECK((fresh != item(0) && fresh != item(1)));
    CHECK(ag4_replace_item_text(f.h.file, fresh, "Un", nullptr) == AG4_OK);
    CHECK(set_text(f.h, id, kNam, "Une", "fra", &again).status == AG4_OK);
    CHECK(again == fresh);
    CHECK(ag4_append_item_text(f.h.file, item(0), "x", nullptr) == AG4_UNSUPPORTED);   // one text per language
    CHECK(ag4_remove_item(f.h.file, item(2), nullptr) == AG4_OK);
    CHECK(ag4_replace_item_text(f.h.file, item(2), "x", nullptr) == AG4_NOT_FOUND);
    CHECK(set_bytes(f.h, id, kXyz, mb::cat({mb::u16(mb::pack_language("und")), mb::text("+48.2+016.3/")})).status == AG4_OK);
    CHECK(set_text(f.h, id, "nam", "x").status == AG4_INVALID_ARGUMENT);
    CHECK(set_text(f.h, id, kNam, "x", "english").status == AG4_INVALID_ARGUMENT);
    CHECK(call([&](ag4_error** e) { return ag4_set_item_text(f.h.file, id, kNam.c_str(), "a description", nullptr, "x", nullptr, e); }).status == AG4_INVALID_ARGUMENT);
    CHECK(set_bytes(f.h, id, kNam, mb::text("x")).status == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(set_text(f.h, id, kNam, std::string(65536, 'x')).status == AG4_VALUE_TOO_LARGE);
    CHECK(ag4_set_tag_field(f.h.file, id, AG4_FIELD_BPM, "120", nullptr) == AG4_UNSUPPORTED);
    CHECK(add_picture(f.h, id, AG4_PICTURE_FRONT_COVER, kJpeg).status == AG4_UNSUPPORTED);
    saved(f.h);
    const int64_t now = find_tag(f.h, TagType::Mp4Udta, "moov/udta");
    CHECK(items(f.h, now) == Strings{kNam + "/eng=One", kNam + "/deu=Zwei", kNam + "/fra=Une", kXyz + "/und=+48.2+016.3/"});
}

TEST_CASE("mp4 other save: the calls on 3GPP boxes, with their picture", "[mp4-write][api]") {
    const Bytes b = with(mb::udta({mb::asset_text("titl", "eng", "Title"), mb::asset_yrrc(1999), mb::asset_kywd("eng", {"one", "two"})}).bytes);
    const TagFile f(b, "song.3gp");
    const int64_t id = find_tag(f.h, TagType::Asset3gpp, "moov/udta");
    REQUIRE(id != 0);
    const auto item = [&](size_t n) { return static_cast<int64_t>(tag(f.h, id).items[n].id); };
    CHECK(set_text(f.h, id, "titl", "Titel", "deu").status == AG4_OK);
    CHECK(set_text(f.h, id, "yrrc", "2026").status == AG4_OK);
    CHECK(set_text(f.h, id, "yrrc", "65536").status == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(set_text(f.h, id, "yrrc", "2026", "eng").status == AG4_INVALID_ARGUMENT);
    CHECK(ag4_append_item_text(f.h.file, item(2), "three", nullptr) == AG4_OK);
    CHECK(ag4_append_item_text(f.h.file, item(0), "x", nullptr) == AG4_UNSUPPORTED);
    CHECK(set_text(f.h, id, "xxxx", "x").status == AG4_INVALID_ARGUMENT);
    CHECK(set_text(f.h, id, "thmb", "x").status == AG4_UNSUPPORTED);
    CHECK(set_text(f.h, id, "loci", "Berlin").status == AG4_UNSUPPORTED);   // a new one needs its position
    // S26: a JPEG of the type Other without a description
    CHECK(add_picture(f.h, id, AG4_PICTURE_FRONT_COVER, kJpeg).status == AG4_UNSUPPORTED);
    CHECK(add_picture(f.h, id, AG4_PICTURE_OTHER, kPng).status == AG4_UNSUPPORTED);
    CHECK(add_picture(f.h, id, AG4_PICTURE_OTHER, kJpeg, "text").status == AG4_UNSUPPORTED);
    int64_t gone = 0;
    CHECK(add_picture(f.h, id, AG4_PICTURE_OTHER, kJpeg, nullptr, &gone).status == AG4_OK);
    CHECK(ag4_remove_picture(f.h.file, gone, nullptr) == AG4_OK);
    CHECK(add_picture(f.h, id, AG4_PICTURE_OTHER, kJpeg).status == AG4_OK);
    saved(f.h);
    int64_t now = find_tag(f.h, TagType::Asset3gpp, "moov/udta");
    CHECK(tag_field(f.h, now, AG4_FIELD_YEAR) == "2026");
    CHECK(tag(f.h, now).items[2].texts == Strings{"one", "two", "three"});
    REQUIRE(f.h.file->model.pictures.size() == 1);
    REQUIRE(ag4_remove_picture(f.h.file, static_cast<int64_t>(f.h.file->model.pictures.front().id), nullptr) == AG4_OK);
    saved(f.h);
    now = find_tag(f.h, TagType::Asset3gpp, "moov/udta");
    CHECK(f.h.file->model.pictures.empty());
    CHECK(tag(f.h, now).items.size() == 4);
}

TEST_CASE("mp4 other save: the calls on mdta, with the artwork", "[mp4-write][api]") {
    const TagFile f(with(mb::mdta_meta({{"mdta", kTitle}}, {mb::mdta_text(1, kTitle, "Title")}).bytes), "song.mov");
    const auto id = [&] { return find_tag(f.h, TagType::Mp4Mdta, "moov/meta"); };
    REQUIRE(id() != 0);
    const int64_t title = static_cast<int64_t>(tag(f.h, id()).items.front().id);
    int64_t item = 0;
    CHECK(set_text(f.h, id(), kTitle, "New", nullptr, &item).status == AG4_OK);
    CHECK(item == title);
    CHECK(ag4_append_item_text(f.h.file, title, "Second", nullptr) == AG4_OK);
    CHECK(set_text(f.h, id(), "my.own.key", "Value").status == AG4_OK);
    CHECK(set_text(f.h, id(), "com.apple.quicktime.rating.user", "4.5").status == AG4_OK);
    CHECK(set_text(f.h, id(), "com.apple.quicktime.rating.user", "abc").status == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK(set_text(f.h, id(), "#1", "x").status == AG4_INVALID_ARGUMENT);
    CHECK(set_text(f.h, id(), kTitle, "x", "eng").status == AG4_INVALID_ARGUMENT);
    CHECK(add_picture(f.h, id(), AG4_PICTURE_OTHER, kJpeg).status == AG4_UNSUPPORTED);
    CHECK(add_picture(f.h, id(), AG4_PICTURE_FRONT_COVER, kJpeg, "text").status == AG4_UNSUPPORTED);
    CHECK(add_picture(f.h, id(), AG4_PICTURE_FRONT_COVER, kJpeg).status == AG4_OK);
    CHECK(add_picture(f.h, id(), AG4_PICTURE_FRONT_COVER, mb::text("no known image")).status == AG4_OK);
    saved(f.h);
    CHECK(has(messages(f.h), "type numbers only for JPEG, PNG and BMP"));
    CHECK(tag_field(f.h, id(), AG4_FIELD_TITLE) == "New");
    CHECK(f.h.file->model.pictures.size() == 2);
    const int64_t first = static_cast<int64_t>(f.h.file->model.pictures.front().id);
    REQUIRE(ag4_remove_picture(f.h.file, first, nullptr) == AG4_OK);
    saved(f.h);
    CHECK(f.h.file->model.pictures.size() == 1);
    // S31: all items gone, and a new tag in the boxes that are left
    REQUIRE(ag4_remove_tag(f.h.file, id(), nullptr) == AG4_OK);
    saved(f.h);
    CHECK(id() == 0);
    set_field(f.h, add(f.h, AG4_TAG_MP4_MDTA), AG4_FIELD_ALBUM, "Album");
    saved(f.h);
    CHECK(items(f.h, id()) == Strings{"com.apple.quicktime.album=Album"});
}

TEST_CASE("mp4 other save: bytes over a picture count once for MaxPicturesPerFile", "[mp4-write][api]") {
    struct Kind {
        const char* name;
        Bytes extra;
        TagType type;
        const char *path, *key;
        Bytes bytes;
        int32_t picture;
    };
    const std::vector<Kind> kinds = {
        {"thmb", mb::udta({mb::asset_text("titl", "eng", "T"), mb::asset_thmb(kJpeg)}).bytes, TagType::Asset3gpp, "moov/udta", "thmb", mb::cat({mb::text("jpeg"), kJpeg}), AG4_PICTURE_OTHER},
        {"artwork", mb::mdta_meta({{"mdta", "com.apple.quicktime.artwork"}}, {mb::mdta_item(1, "com.apple.quicktime.artwork", {mb::data_atom(13, kJpeg)}, {})}).bytes, TagType::Mp4Mdta, "moov/meta", "com.apple.quicktime.artwork", kPng,
         AG4_PICTURE_FRONT_COVER}};
    for (const Kind& k : kinds) {
        INFO(k.name);
        ag4_config* config = nullptr;
        REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
        REQUIRE(ag4_config_set_int(config, AG4_OPT_MAX_PICTURES_PER_FILE, 1, nullptr) == AG4_OK);
        ag4_call_options open{};
        open.struct_size = sizeof open;
        open.config = config;
        const testsupport::TempDir dir;
        const std::filesystem::path path = dir.path() / "song.mov";
        testsupport::write_file(path, with(k.extra));
        Handle h;
        REQUIRE(ag4_open(testsupport::utf8(path).c_str(), &open, &h.file, nullptr) == AG4_OK);
        ag4_config_free(config);
        REQUIRE(h.file->model.pictures.size() == 1);
        const int64_t id = find_tag(h, k.type, k.path);
        CHECK(add_picture(h, id, k.picture, kJpeg).status == AG4_LIMIT_EXCEEDED);
        int64_t item = 0;
        CHECK(set_bytes(h, id, k.key, k.bytes, &item).status == AG4_OK);   // the place of the one that is there
        CHECK(item == static_cast<int64_t>(h.file->model.pictures.front().item_id));
        CHECK(set_bytes(h, id, k.key, k.bytes).status == AG4_OK);
        CHECK(ag4::pictures_after_changes(*h.file) == 1);
        CHECK(ag4_remove_item(h.file, item, nullptr) == AG4_OK);
        CHECK(ag4::pictures_after_changes(*h.file) == 0);
        CHECK(add_picture(h, id, k.picture, kJpeg).status == AG4_OK);
        CHECK(ag4::pictures_after_changes(*h.file) == 1);
        saved(h);
        CHECK(h.file->model.pictures.size() == 1);
    }
}

TEST_CASE("mp4 other save: a new tag beside one that stays, or without its place, is refused at the call", "[mp4-write][api]") {
    const Bytes both = with(mb::cat({mb::udta({mb::qt_text_item(mb::cc("nam"), {mb::qt_string_iso("eng", "T")}), mb::asset_text("titl", "eng", "T")}).bytes,
                                     mb::mdta_meta({{"mdta", kTitle}}, {mb::mdta_text(1, kTitle, "T")}).bytes}));
    const TagFile f(both, "song.mov");
    for (const int32_t type : {AG4_TAG_MP4_UDTA, AG4_TAG_3GPP_ASSET, AG4_TAG_MP4_MDTA}) {
        INFO(type);
        const Called c = refused_add(f.h, type);
        CHECK(c.status == AG4_UNSUPPORTED);
        CHECK(has(c.message, "change them, or remove them first"));
    }
    const Called other = refused_add(f.h, AG4_TAG_ID3V2_IN_CONTAINER);   // S34: one `meta` in moov
    CHECK(other.status == AG4_UNSUPPORTED);
    CHECK(has(other.message, "another handler"));
    CHECK(refused_add(f.h, AG4_TAG_MP4_CHAPTERS).status == AG4_UNSUPPORTED);
    CHECK(f.h.file->tag_edits.empty());
    const TagFile g(with({}), "song.mov");
    for (const int32_t type : {AG4_TAG_MP4_UDTA, AG4_TAG_3GPP_ASSET, AG4_TAG_MP4_MDTA}) {   // a second new one
        add(g.h, type);
        CHECK(refused_add(g.h, type).status == AG4_UNSUPPORTED);
    }
    const TagFile id(with(id32_meta({id32("eng", mb::id3v2_text_tag({{"TIT2", "T"}}))})), "song.mov");
    CHECK(refused_add(id.h, AG4_TAG_MP4_MDTA).status == AG4_UNSUPPORTED);
}

TEST_CASE("mp4 other save: two new tags that need the meta of moov are refused at the call", "[mp4-write][api]") {
    for (const bool mdta_first : {true, false}) {
        const TagFile f(with({}), "song.mov");
        add(f.h, mdta_first ? AG4_TAG_MP4_MDTA : AG4_TAG_ID3V2_IN_CONTAINER);
        const Called c = refused_add(f.h, mdta_first ? AG4_TAG_ID3V2_IN_CONTAINER : AG4_TAG_MP4_MDTA);
        CHECK(c.status == AG4_UNSUPPORTED);
        CHECK(has(c.message, "only one 'meta'"));
    }
}

TEST_CASE("mp4 other save: damaged tags can be removed, not changed", "[mp4-write][api]") {
    const Bytes b = with(mb::udta({mb::asset_text("titl", "eng", "Title"), mb::raw(mb::full_box("kywd", 0, 0, mb::cat({mb::u16(mb::pack_language("eng")), mb::u8(3)})))}).bytes);   // no keyword
    const TagFile f(b, "song.3gp");
    const int64_t id = find_tag(f.h, TagType::Asset3gpp, "moov/udta");
    REQUIRE(id != 0);
    REQUIRE(tag(f.h, id).damaged);
    CHECK(set_text(f.h, id, "titl", "x").status == AG4_UNSUPPORTED);
    CHECK(ag4_set_tag_field(f.h.file, id, AG4_FIELD_TITLE, "x", nullptr) == AG4_UNSUPPORTED);
    CHECK(add_picture(f.h, id, AG4_PICTURE_OTHER, kJpeg).status == AG4_UNSUPPORTED);
    CHECK(ag4_remove_tag(f.h.file, id, nullptr) == AG4_OK);
    saved(f.h);
    CHECK(f.h.file->model.tags.empty());
}

TEST_CASE("mp4 other save: a phone video keeps its tracks and the place of recording", "[mp4-write][api]") {   // Review Focus 1
    mb::MovieSpec m = song();
    m.mdat_first = true;
    m.moov_extra = mb::join({mb::udta({mb::qt_text_item(mb::cc("xyz"), {mb::qt_string_iso("und", "+48.2082+016.3738/")})}),
                             mb::mdta_meta({{"mdta", "com.apple.quicktime.location.ISO6709"}, {"mdta", kTitle}},
                                           {mb::mdta_text(1, "com.apple.quicktime.location.ISO6709", "+48.2082+016.3738/"), mb::mdta_text(2, kTitle, "Clip")})});
    const TagFile f(mb::file_of(m).bytes, "clip.mov");
    const auto digest = [&] {
        std::vector<uint8_t> out(16, 0);
        int32_t scheme = 0;
        REQUIRE(ag4_audio_digest(f.h.file, AG4_DIGEST_MD5, nullptr, out.data(), 16, &scheme, nullptr) == AG4_OK);
        return out;
    };
    const auto before = digest();
    set_field(f.h, find_tag(f.h, TagType::Mp4Mdta, "moov/meta"), AG4_FIELD_TITLE, "A new title for the clip that is much longer than before");
    set_field(f.h, find_tag(f.h, TagType::Mp4Udta, "moov/udta"), AG4_FIELD_TITLE, "A title beside the place");
    saved(f.h);
    CHECK(digest() == before);
    CHECK(items(f.h, find_tag(f.h, TagType::Mp4Mdta, "moov/meta")).front() == "com.apple.quicktime.location.ISO6709=+48.2082+016.3738/");
    CHECK(items(f.h, find_tag(f.h, TagType::Mp4Udta, "moov/udta")).front() == kXyz + "/und=+48.2082+016.3738/");
}

TEST_CASE("mp4 other save: user data of a track and of the movie, and two runs, keep apart", "[mp4-write][api]") {   // Review Focus 5
    const auto text = [](const char* key, const char* value) { return mb::qt_text_item(mb::cc(key), {mb::qt_string_iso("eng", value)}); };
    mb::MovieSpec m = song();
    m.moov_extra = mb::udta({text("nam", "Movie"), mb::itunes_meta({mb::text_item(mb::cc("nam"), "iTunes")}), text("cmt", "Second run")});
    m.tracks.front().extra = mb::udta({text("nam", "Track")});
    const TagFile f(mb::file_of(m).bytes, "song.mov");
    const size_t count = f.h.file->model.tags.size();
    REQUIRE(count == 4);
    set_field(f.h, find_tag(f.h, TagType::Mp4Udta, "moov/udta", 0), AG4_FIELD_TITLE, "Movie, changed and longer than before");
    set_field(f.h, find_tag(f.h, TagType::Mp4Udta, "moov/udta", 1), AG4_FIELD_COMMENT, "Second run, changed");
    set_field(f.h, find_tag(f.h, TagType::Mp4Udta, "moov/trak/udta"), AG4_FIELD_TITLE, "Track, changed");
    set_field(f.h, find_tag(f.h, TagType::Mp4Ilst, "moov/udta/meta"), AG4_FIELD_TITLE, "iTunes, changed");
    saved(f.h);
    CHECK(f.h.file->model.tags.size() == count);
    CHECK(tag_field(f.h, find_tag(f.h, TagType::Mp4Udta, "moov/udta", 0), AG4_FIELD_TITLE) == "Movie, changed and longer than before");
    CHECK(tag_field(f.h, find_tag(f.h, TagType::Mp4Udta, "moov/udta", 1), AG4_FIELD_COMMENT) == "Second run, changed");
    CHECK(tag_field(f.h, find_tag(f.h, TagType::Mp4Udta, "moov/trak/udta"), AG4_FIELD_TITLE) == "Track, changed");
    CHECK(tag_field(f.h, find_tag(f.h, TagType::Mp4Ilst, "moov/udta/meta"), AG4_FIELD_TITLE) == "iTunes, changed");
}

TEST_CASE("mp4 other save: all kinds inside the boxes and a tag behind them in one save", "[mp4-write][api]") {
    const TagFile f(with({}, id32_meta({id32("eng", mb::id3v2_text_tag({{"TIT2", "T"}}))})), "song.mov");
    set_field(f.h, find_tag(f.h, TagType::Id3v2InContainer, "meta"), AG4_FIELD_TITLE, "in ID32, and longer than it was");
    for (const auto& [type, title] : {std::pair{AG4_TAG_3GPP_ASSET, "3gpp"}, std::pair{AG4_TAG_MP4_MDTA, "mdta"}, std::pair{AG4_TAG_MP4_ILST, "ilst"}, std::pair{AG4_TAG_MP4_UDTA, "udta"},
                                      std::pair{AG4_TAG_APE2, "ape"}})
        set_field(f.h, add(f.h, type), AG4_FIELD_TITLE, title);
    saved(f.h);
    const std::string told = messages(f.h);
    CHECK(tag_field(f.h, find_tag(f.h, TagType::Id3v2InContainer, "meta"), AG4_FIELD_TITLE) == "in ID32, and longer than it was");
    CHECK(tag_field(f.h, find_tag(f.h, TagType::Asset3gpp, "moov/udta"), AG4_FIELD_TITLE) == "3gpp");
    CHECK(tag_field(f.h, find_tag(f.h, TagType::Mp4Mdta, "moov/meta"), AG4_FIELD_TITLE) == "mdta");
    CHECK(tag_field(f.h, find_tag(f.h, TagType::Mp4Ilst, "moov/udta/meta"), AG4_FIELD_TITLE) == "ilst");
    CHECK(tag_field(f.h, find_tag(f.h, TagType::Mp4Udta, "moov/udta"), AG4_FIELD_TITLE) == "udta");
    CHECK(tag_field(f.h, ape_of(f.h), AG4_FIELD_TITLE) == "ape");
    // and all of them away again
    for (const ag4::TagInstance& t : f.h.file->model.tags) REQUIRE(ag4_remove_tag(f.h.file, static_cast<int64_t>(t.id), nullptr) == AG4_OK);
    saved(f.h);
    CHECK(f.h.file->model.tags.empty());
}

TEST_CASE("mp4 other save: what does not fit in place is refused and changes nothing", "[mp4-write][api]") {
    const Bytes b = mb::cat({input("fragmented/removal_over_max_padding"), Bytes{std::byte{0}, std::byte{0}, std::byte{0}, std::byte{8}}, mb::text("moov")});   // a second `moov`
    {
        const TagFile f(b, "song.mov");
        const int64_t id = find_tag(f.h, TagType::Mp4Udta, "moov/udta");
        REQUIRE(id != 0);
        CHECK(set_text(f.h, id, kNam, std::string(60000, 'x')).status == AG4_OK);
        CHECK(save(f.h) == AG4_UNSUPPORTED);
        CHECK((f.contents() == b));
    }
    const Bytes tight = with(mb::udta({mb::qt_text_item(mb::cc("nam"), {mb::qt_string_iso("eng", "Title")})}).bytes);
    const TagFile f(tight, "song.mov");
    const int64_t id = find_tag(f.h, TagType::Mp4Udta, "moov/udta");
    CHECK(set_text(f.h, id, kNam, "Title!").status == AG4_OK);   // one byte too long
    CHECK(save(f.h, AG4_WRITE_IN_PLACE_ONLY) == AG4_UNSUPPORTED);
    CHECK((f.contents() == tight));
    CHECK(set_text(f.h, id, kNam, "Tidle").status == AG4_OK);
    CHECK(AG4_SUCCEEDED(save(f.h, AG4_WRITE_IN_PLACE_ONLY)));
    CHECK(f.contents().size() == tight.size());
}
