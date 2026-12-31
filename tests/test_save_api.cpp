// SPDX-License-Identifier: LGPL-2.1-or-later
// M3 Task 8: the changing calls of the C API (ag4_set_field, ag4_remove_field, ag4_has_changes, ag4_discard_changes, ag4_save_changes,
// ag4_get_save_messages) on files in a temporary directory: the state machine, the report, what is read back, and each refusal.
#include "catch2/catch_amalgamated.hpp"

#include "support/aiff_write_checks.hpp"
#include "support/asf_builder.hpp"
#include "support/executor_fixture.hpp"
#include "support/flac_builder.hpp"
#include "support/flac_write_checks.hpp"
#include "support/id3v2_builder.hpp"
#include "support/memory_io.hpp"
#include "support/mpeg_builder.hpp"
#include "support/tempdir.hpp"
#include "support/wav_write_checks.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace {

using Bytes = std::vector<std::byte>;
namespace fb = testsupport::flacb;

struct Handle {
    ag4_file* file = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { ag4_close(file); }
};

// A file of a temporary directory and the handle opened on it.
struct Disk {
    testsupport::TempDir dir;
    std::filesystem::path local = dir.path() / "song.mp3";
    std::string path = testsupport::utf8(local);
    explicit Disk(const Bytes& bytes, const char* name = "song.mp3") : local(dir.path() / name), path(testsupport::utf8(local)) {
        testsupport::write_file(local, bytes);
    }
    Bytes contents() const { return testsupport::read_file(local); }
};

ag4_status open(Handle& h, const std::string& path, const ag4_call_options* options = nullptr) {
    return ag4_open(path.c_str(), options, &h.file, nullptr);
}

int32_t state_of(const Handle& h) {
    int32_t state = 0;
    REQUIRE(ag4_get_state(h.file, &state) == AG4_OK);
    return state;
}

int32_t changed(const Handle& h) {
    int32_t c = -1;
    REQUIRE(ag4_has_changes(h.file, &c) == AG4_OK);
    return c;
}

std::string field(const Handle& h, int32_t f) {
    int32_t needed = 0;
    const ag4_status st = ag4_get_field(h.file, f, nullptr, 0, &needed, nullptr);
    if (st != AG4_OK && st != AG4_BUFFER_TOO_SMALL) return "<" + std::string(ag4_status_name(st)) + ">";
    std::string out(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_get_field(h.file, f, out.data(), needed, &needed, nullptr) == AG4_OK);
    while (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

ag4_save_report fresh_report() {
    ag4_save_report r{};
    r.struct_size = sizeof r;
    r.strategy = -1;
    return r;
}

std::string message_of(ag4_error* e) {
    if (!e) return {};
    int32_t needed = 0;
    ag4_error_message(e, nullptr, 0, &needed);
    std::string m(static_cast<size_t>(needed), '\0');
    ag4_error_message(e, m.data(), needed, &needed);
    ag4_error_free(e);
    return m;
}

const std::string kNotFound = std::string("<") + ag4_status_name(AG4_NOT_FOUND) + ">";

const Bytes& mp3() {
    static const Bytes b = execfix::example_file();
    return b;
}

}  // namespace

TEST_CASE("save api: a change is pending until it is discarded or saved", "[save-api]") {
    Disk d(mp3());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const std::string before = field(h, AG4_FIELD_TITLE);
    CHECK(state_of(h) == AG4_STATE_ANALYZED);
    CHECK(changed(h) == 0);

    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "Another title", nullptr) == AG4_OK);
    CHECK(changed(h) == 1);
    CHECK(state_of(h) == AG4_STATE_MODIFIED);
    CHECK(field(h, AG4_FIELD_TITLE) == before);   // reads still give the file as analyzed

    REQUIRE(ag4_discard_changes(h.file, nullptr) == AG4_OK);
    CHECK(changed(h) == 0);
    CHECK(state_of(h) == AG4_STATE_ANALYZED);
    CHECK(ag4_discard_changes(h.file, nullptr) == AG4_OK);   // nothing to discard is fine
    CHECK(d.contents() == mp3());
}

TEST_CASE("save api: a save in place reads back, in the handle and after a reopen", "[save-api]") {
    Disk d(mp3());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TRACK, "7", nullptr) == AG4_OK);
    ag4_save_report report = fresh_report();
    ag4_error* err = nullptr;
    REQUIRE(ag4_save_changes(h.file, nullptr, &report, &err) == AG4_OK);
    CHECK(message_of(err).empty());
    CHECK(report.strategy == AG4_SAVE_IN_PLACE);
    CHECK(report.bytes_written > 0);
    CHECK(report.warning_count == 0);
    CHECK(state_of(h) == AG4_STATE_ANALYZED);
    CHECK(changed(h) == 0);
    CHECK(field(h, AG4_FIELD_TITLE) == "New");
    CHECK(field(h, AG4_FIELD_TRACK) == "7");
    CHECK(d.contents().size() == mp3().size());

    Handle again;
    REQUIRE(open(again, d.path) == AG4_OK);
    CHECK(field(again, AG4_FIELD_TITLE) == "New");
    CHECK(field(again, AG4_FIELD_TRACK) == "7");

    // the handle can be changed and saved again: its identity is that of the written file
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_ARTIST, "Somebody", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(field(h, AG4_FIELD_ARTIST) == "Somebody");
}

TEST_CASE("save api: an MP3 file with more than 1 MiB of zeros behind the frames is read, hashed and saved", "[save-api]") {
    // as three files of the library have it (a broken download): the whole file was refused before, its tags with it
    namespace mb = testsupport::mpegb;
    namespace ib = id3v2_builder;
    const Bytes tag = ib::tag_bytes(3, 0, ib::frame("TIT2", ib::text(std::string("\0Snake eyes", 11)), 0, 3), 200);
    const Bytes audio = mb::cbr(200, mb::FrameSpec{}), rest = mb::zeros(1536 * 1024);
    Disk d(mb::cat({tag, audio, rest}));
    Handle h;
    REQUIRE(open(h, d.path) >= 0);
    CHECK(field(h, AG4_FIELD_TITLE) == "Snake eyes");
    ag4_audio_properties p{};
    p.struct_size = sizeof p;
    REQUIRE(ag4_get_audio_properties(h.file, &p, nullptr) == AG4_OK);
    CHECK(p.duration_ms == 200ll * 1152 * 1000 / 44100);
    CHECK(p.samples_exact == 0);
    const auto md5 = [](const Handle& x) {
        std::vector<uint8_t> out(16);
        REQUIRE(ag4_audio_digest(x.file, AG4_DIGEST_MD5, nullptr, out.data(), 16, nullptr, nullptr) == AG4_OK);
        return out;
    };
    const std::vector<uint8_t> before = md5(h);
    Disk alone(audio);
    Handle a;
    REQUIRE(open(a, alone.path) == AG4_OK);
    CHECK(before == md5(a));   // the frames alone
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, std::string(5000, 'x').c_str(), nullptr) == AG4_OK);   // a rebuild
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) >= 0);
    Handle again;
    REQUIRE(open(again, d.path) >= 0);
    CHECK(field(again, AG4_FIELD_TITLE) == std::string(5000, 'x'));
    CHECK(md5(again) == before);
    const Bytes saved = d.contents(), behind = mb::cat({audio, rest});
    REQUIRE(saved.size() > behind.size());
    CHECK(std::equal(behind.begin(), behind.end(), saved.end() - static_cast<std::ptrdiff_t>(behind.size())));   // every byte behind the tag stays
}

TEST_CASE("save api: a tag that grows is a rebuild and the report says so", "[save-api]") {
    Disk d(mp3());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const std::string long_lyrics(5000, 'x');
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_LYRICS, long_lyrics.c_str(), nullptr) == AG4_OK);
    ag4_save_report report = fresh_report();
    REQUIRE(ag4_save_changes(h.file, nullptr, &report, nullptr) == AG4_OK);
    CHECK(report.strategy == AG4_SAVE_REBUILD);
    CHECK(report.bytes_written == static_cast<int64_t>(d.contents().size()));
    CHECK(d.contents().size() > mp3().size());
    CHECK(field(h, AG4_FIELD_LYRICS) == long_lyrics);
    std::vector<std::string> names;
    for (const auto& e : std::filesystem::directory_iterator(d.dir.path())) names.push_back(testsupport::utf8(e.path().filename()));
    CHECK(names == std::vector<std::string>{"song.mp3"});
}

TEST_CASE("save api: a warning of the save is OkWithWarnings, in the error object, the report and the messages", "[save-api]") {
    Disk d(mp3());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const std::string long_title(5000, 'x');   // the ID3v1 tag keeps 30 bytes of it
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, long_title.c_str(), nullptr) == AG4_OK);
    ag4_save_report report = fresh_report();
    ag4_error* err = nullptr;
    REQUIRE(ag4_save_changes(h.file, nullptr, &report, &err) == AG4_OK_WITH_WARNINGS);
    REQUIRE(err != nullptr);
    int32_t needed = 0;
    CHECK(ag4_error_warning(err, 0, nullptr, 0, &needed) == AG4_OK);
    ag4_error_free(err);
    CHECK(report.warning_count == 1);
    CHECK(state_of(h) == AG4_STATE_ANALYZED);
    CHECK(field(h, AG4_FIELD_TITLE) == long_title);   // the ID3v2 tag has all of it

    CHECK(ag4_get_save_messages(h.file, nullptr, 0, &needed, nullptr) == AG4_OK);
    std::string text(static_cast<size_t>(needed), char{});
    CHECK(ag4_get_save_messages(h.file, text.data(), needed, &needed, nullptr) == AG4_OK);
    CHECK(text.find("warning	ID3v1 Title") == 0);
}

TEST_CASE("save api: removing a field removes it", "[save-api]") {
    Disk d(mp3());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(field(h, AG4_FIELD_TITLE) != kNotFound);
    REQUIRE(ag4_remove_field(h.file, AG4_FIELD_TITLE, nullptr) == AG4_OK);
    CHECK(state_of(h) == AG4_STATE_MODIFIED);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(field(h, AG4_FIELD_TITLE) == kNotFound);
}

TEST_CASE("save api: a save without changes writes nothing", "[save-api]") {
    Disk d(mp3());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    ag4_save_report report = fresh_report();
    CHECK(ag4_save_changes(h.file, nullptr, &report, nullptr) == AG4_OK);
    CHECK(report.strategy == AG4_SAVE_NONE);
    CHECK(report.bytes_written == 0);
    CHECK(d.contents() == mp3());
    CHECK(state_of(h) == AG4_STATE_ANALYZED);

}

TEST_CASE("save api: the arguments are checked", "[save-api]") {
    Disk d(mp3());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    CHECK(ag4_set_field(nullptr, AG4_FIELD_TITLE, "x", nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_set_field(h.file, AG4_FIELD_NONE, "x", nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_set_field(h.file, 9999, "x", nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_set_field(h.file, AG4_FIELD_TITLE, nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_set_field(h.file, AG4_FIELD_TITLE, "\xC3\x28", nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_remove_field(h.file, AG4_FIELD_NONE, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_has_changes(h.file, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_discard_changes(nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    ag4_save_report small{};
    small.struct_size = 4;
    CHECK(ag4_save_changes(h.file, nullptr, &small, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(changed(h) == 0);
    CHECK(state_of(h) == AG4_STATE_ANALYZED);
}

TEST_CASE("save api: a value above MaxTagSize is LimitExceeded and changes nothing", "[save-api]") {
    Disk d(mp3());
    ag4_config* config = nullptr;
    REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(config, AG4_OPT_MAX_TAG_SIZE, 5000, nullptr) == AG4_OK);
    ag4_call_options options{};
    options.struct_size = sizeof options;
    options.config = config;
    Handle h;
    REQUIRE(open(h, d.path, &options) == AG4_OK);
    const std::string big(6000, 'y');
    CHECK(ag4_set_field(h.file, AG4_FIELD_TITLE, big.c_str(), nullptr) == AG4_LIMIT_EXCEEDED);
    CHECK(changed(h) == 0);
    CHECK(state_of(h) == AG4_STATE_ANALYZED);
    ag4_config_free(config);
}

TEST_CASE("save api: a handle whose rules write no tag and a handle with custom I/O cannot be changed", "[save-api]") {
    SECTION("the list None") {
        // a synthetic .wma file from the builder of the reader tests
        Disk d(testsupport::asfb::build(testsupport::asfb::FileSpec{}).bytes, "song.wma");
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        ag4_config* config = nullptr;
        REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
        REQUIRE(ag4_config_load(config, "Asf.Write = None", -1, nullptr) == AG4_OK);
        REQUIRE(ag4_set_tag_rules(h.file, config, nullptr) == AG4_OK);
        ag4_config_free(config);
        ag4_error* err = nullptr;
        CHECK(ag4_set_field(h.file, AG4_FIELD_TITLE, "x", &err) == AG4_UNSUPPORTED);
        const std::string message = message_of(err);
        CHECK(message.find("the Write list names no tag") != std::string::npos);
        CHECK(ag4_remove_field(h.file, AG4_FIELD_TITLE, nullptr) == AG4_UNSUPPORTED);
        CHECK(changed(h) == 0);
        CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);   // nothing to save
    }
    SECTION("custom I/O") {
        writecheck::Mp3 m{Bytes(mp3())};
        ag4_error* err = nullptr;
        CHECK(ag4_set_field(m.file, AG4_FIELD_TITLE, "x", &err) == AG4_UNSUPPORTED);
        CHECK(message_of(err).find("custom I/O") != std::string::npos);
        int32_t c = -1;
        CHECK(ag4_has_changes(m.file, &c) == AG4_OK);
        CHECK(c == 0);
        CHECK(ag4_save_changes(m.file, nullptr, nullptr, nullptr) == AG4_OK);   // nothing to save
    }
}

// ---- failures: where the handle ends up

namespace {

struct Progress {
    ag4_file* file = nullptr;
    int calls = 0;
    int cancel_at = -1;
    ag4_status read_status = AG4_OK, set_status = AG4_OK, other_thread_status = AG4_OK;
};

int32_t AG4_CALL on_progress(void* user, int64_t, int64_t) {
    Progress& p = *static_cast<Progress*>(user);
    if (p.calls++ == 0 && p.file) {
        int32_t count = 0;
        p.read_status = ag4_get_field_count(p.file, AG4_FIELD_TITLE, &count, nullptr);   // the same thread may read (concept 4.2)
        p.set_status = ag4_set_field(p.file, AG4_FIELD_ARTIST, "x", nullptr);            // but not change
        std::thread other([&] {
            int32_t changed = 0;
            p.other_thread_status = ag4_has_changes(p.file, &changed);
        });
        other.join();
    }
    return p.calls - 1 == p.cancel_at ? 1 : 0;
}

ag4_call_options with(Progress& p) {
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.progress = &on_progress;
    o.user = &p;
    return o;
}

}  // namespace

TEST_CASE("save api: a cancelled save leaves the file and keeps the changes, and the save can be repeated", "[save-api]") {
    Disk d(mp3());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    const std::string long_lyrics(5000, 'x');
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_LYRICS, long_lyrics.c_str(), nullptr) == AG4_OK);
    Progress p;
    p.cancel_at = 1;
    const ag4_call_options options = with(p);
    CHECK(ag4_save_changes(h.file, &options, nullptr, nullptr) == AG4_CANCELLED);
    CHECK(d.contents() == mp3());
    CHECK(state_of(h) == AG4_STATE_MODIFIED);
    CHECK(changed(h) == 1);
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
    CHECK(state_of(h) == AG4_STATE_ANALYZED);
    CHECK(field(h, AG4_FIELD_LYRICS) == long_lyrics);
}

TEST_CASE("save api: during the save the same thread may read the handle, nothing else may touch it", "[save-api]") {
    Disk d(mp3());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_LYRICS, std::string(5000, 'x').c_str(), nullptr) == AG4_OK);
    Progress p;
    p.file = h.file;
    const ag4_call_options options = with(p);
    REQUIRE(ag4_save_changes(h.file, &options, nullptr, nullptr) == AG4_OK);
    CHECK(p.calls > 1);
    CHECK(p.read_status == AG4_OK);
    CHECK(p.set_status == AG4_BUSY);
    CHECK(p.other_thread_status == AG4_BUSY);
    CHECK(state_of(h) == AG4_STATE_ANALYZED);
}

TEST_CASE("save api: a file that changed is FileChanged and the handle is invalid", "[save-api]") {
    Disk d(mp3());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    Bytes other = mp3();
    other[5000] ^= std::byte{0x55};   // one byte in the audio, the size stays
    testsupport::write_file(d.local, other);
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_FILE_CHANGED);
    CHECK(d.contents() == other);
    CHECK(state_of(h) == AG4_STATE_INVALID);
    CHECK(ag4_set_field(h.file, AG4_FIELD_ARTIST, "x", nullptr) == AG4_WRONG_STATE);
    CHECK(ag4_discard_changes(h.file, nullptr) == AG4_WRONG_STATE);
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_WRONG_STATE);
    int32_t c = -1;
    CHECK(ag4_has_changes(h.file, &c) == AG4_OK);
}

TEST_CASE("save api: a read-only file is ReadOnlyFile and the changes stay", "[save-api]") {
    Disk d(mp3());
    std::filesystem::permissions(d.local, std::filesystem::perms::owner_read, std::filesystem::perm_options::replace);
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_READ_ONLY_FILE);
    CHECK(state_of(h) == AG4_STATE_MODIFIED);
    CHECK(changed(h) == 1);
    std::filesystem::permissions(d.local, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace);
    CHECK(d.contents() == mp3());
}

TEST_CASE("save api: the messages of a save are those the report counts", "[save-api]") {
    Disk d(mp3());
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    int32_t needed = -1;
    CHECK(ag4_get_save_messages(h.file, nullptr, 0, &needed, nullptr) == AG4_OK);
    CHECK(needed == 1);   // before the first save: empty, the terminator only
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    ag4_save_report report = fresh_report();
    REQUIRE(ag4_save_changes(h.file, nullptr, &report, nullptr) == AG4_OK);
    CHECK(ag4_get_save_messages(h.file, nullptr, 0, &needed, nullptr) == AG4_OK);
    std::string text(static_cast<size_t>(needed), char{});
    REQUIRE(ag4_get_save_messages(h.file, text.data(), needed, &needed, nullptr) == AG4_OK);
    while (!text.empty() && text.back() == char{}) text.pop_back();
    const auto lines = static_cast<int32_t>(std::count(text.begin(), text.end(), 10));
    CHECK(lines == report.warning_count + report.info_count);
    CHECK(ag4_get_save_messages(nullptr, nullptr, 0, &needed, nullptr) == AG4_INVALID_ARGUMENT);
}

// Found by the roundtrip over real files: frames followed by filler text where the padding belongs ("MP3ext V3.3.19(unicode) ").
TEST_CASE("save api: a tag with filler text behind its frames is rewritten without it, with a warning", "[save-api]") {
    namespace ib = id3v2_builder;
    Bytes frames = ib::frame("TIT2", execfix::mb::cat({ib::b({0}), execfix::mb::text("Old title")}), 0, 3);
    ib::put(frames, ib::frame("TPE1", execfix::mb::cat({ib::b({0}), execfix::mb::text("Old artist")}), 0, 3));
    const std::string unit = "MP3ext V3.3.19(unicode) ";
    for (size_t i = 0; i < 112; ++i) frames.push_back(static_cast<std::byte>(unit[i % unit.size()]));
    const Bytes audio = execfix::audio_10000();
    Disk d(execfix::mb::cat({ib::tag_bytes(3, 0, frames), audio}));
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "New title", nullptr) == AG4_OK);
    ag4_save_report report = fresh_report();
    ag4_error* err = nullptr;
    CHECK(ag4_save_changes(h.file, nullptr, &report, &err) == AG4_OK_WITH_WARNINGS);
    CHECK_FALSE(message_of(err).empty());   // message_of frees the error
    CHECK(report.warning_count == 1);
    int32_t needed = 0;
    REQUIRE(ag4_get_save_messages(h.file, nullptr, 0, &needed, nullptr) == AG4_OK);
    std::string messages(static_cast<size_t>(needed), char{});
    REQUIRE(ag4_get_save_messages(h.file, messages.data(), needed, &needed, nullptr) == AG4_OK);
    CHECK(messages.find("were dropped") != std::string::npos);

    Handle again;
    REQUIRE(open(again, d.path) == AG4_OK);
    CHECK(field(again, AG4_FIELD_TITLE) == "New title");
    CHECK(field(again, AG4_FIELD_ARTIST) == "Old artist");   // the frame before the filler was kept
    const Bytes now = d.contents();
    const Bytes filler = execfix::mb::text("MP3ext");
    CHECK(std::search(now.begin(), now.end(), filler.begin(), filler.end()) == now.end());
    CHECK(Bytes(now.end() - static_cast<std::ptrdiff_t>(audio.size()), now.end()) == audio);   // the audio is the last bytes, unchanged
}

TEST_CASE("save api: a FLAC file - a title in place, then a long lyrics as a rebuild; frames and STREAMINFO are byte-identical", "[save-api][flac]") {
    const Bytes original = flacwrite::flac_stream({fb::vorbis_comment("ref", {"TITLE=Old"}), fb::padding(300)});
    Disk d(original, "song.flac");
    const flacwrite::Chain before = flacwrite::parse_chain(original);
    const Bytes frames(original.begin() + static_cast<std::ptrdiff_t>(before.audio_start), original.end());
    const Bytes streaminfo = flacwrite::payload_of(original, before, 0);
    REQUIRE(!streaminfo.empty());

    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    CHECK(field(h, AG4_FIELD_TITLE) == "Old");
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    ag4_save_report report = fresh_report();
    REQUIRE(ag4_save_changes(h.file, nullptr, &report, nullptr) == AG4_OK);
    CHECK(report.strategy == AG4_SAVE_IN_PLACE);
    CHECK(field(h, AG4_FIELD_TITLE) == "New");

    const auto check_audio = [&] {
        const Bytes now = d.contents();
        const flacwrite::Chain c = flacwrite::parse_chain(now);
        CHECK(flacwrite::chain_is_valid(c));
        CHECK(Bytes(now.begin() + static_cast<std::ptrdiff_t>(c.audio_start), now.end()) == frames);
        CHECK(flacwrite::payload_of(now, c, 0) == streaminfo);
    };
    check_audio();
    CHECK(d.contents().size() == original.size());

    const std::string long_lyrics(5000, 'x');
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_LYRICS, long_lyrics.c_str(), nullptr) == AG4_OK);
    report = fresh_report();
    REQUIRE(ag4_save_changes(h.file, nullptr, &report, nullptr) == AG4_OK);
    CHECK(report.strategy == AG4_SAVE_REBUILD);
    check_audio();

    Handle again;
    REQUIRE(open(again, d.path) == AG4_OK);
    CHECK(field(again, AG4_FIELD_TITLE) == "New");
    CHECK(field(again, AG4_FIELD_LYRICS) == long_lyrics);
}

TEST_CASE("save api: a WAV file - a title in place, then a disc number the INFO list cannot hold as a rebuild with a new id3 chunk; the data is byte-identical",
          "[save-api][wav]") {
    namespace rb = testsupport::riffb;
    const auto zstr = [](const std::string& id, const std::string& v) {
        Bytes b;
        for (char c : v) b.push_back(static_cast<std::byte>(c));
        b.push_back(std::byte{0});
        return rb::Chunk{id, b, {}};
    };
    const Bytes original = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::list("INFO", {zstr("INAM", "Old")}), rb::Chunk{"JUNK", Bytes(200), {}},
                                                     rb::data(rb::pcm_payload(100, 2, 16))});
    Disk d(original, "song.wav");
    const Bytes data = wavwrite::payload(original, *wavwrite::find(wavwrite::parse_form(original), "data"));

    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    CHECK(field(h, AG4_FIELD_TITLE) == "Old");
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    ag4_save_report report = fresh_report();
    REQUIRE(ag4_save_changes(h.file, nullptr, &report, nullptr) == AG4_OK);
    CHECK(report.strategy == AG4_SAVE_IN_PLACE);
    CHECK(field(h, AG4_FIELD_TITLE) == "New");
    CHECK(d.contents().size() == original.size());
    {
        const Bytes now = d.contents();
        const wavwrite::Form form = wavwrite::parse_form(now);
        CHECK(wavwrite::payload(now, *wavwrite::find(form, "data")) == data);
    }

    REQUIRE(ag4_set_field(h.file, AG4_FIELD_DISC, "7", nullptr) == AG4_OK);
    report = fresh_report();
    REQUIRE(ag4_save_changes(h.file, nullptr, &report, nullptr) == AG4_OK);
    CHECK(report.strategy == AG4_SAVE_REBUILD);
    const Bytes now = d.contents();
    const wavwrite::Form form = wavwrite::parse_form(now);
    CHECK(form.size == now.size() - 8);
    CHECK(wavwrite::find(form, "id3 ") != nullptr);
    CHECK(wavwrite::payload(now, *wavwrite::find(form, "data")) == data);

    Handle again;
    REQUIRE(open(again, d.path) == AG4_OK);
    CHECK(field(again, AG4_FIELD_DISC) == "7");
    CHECK(field(again, AG4_FIELD_TITLE) == "New");
}

TEST_CASE("save api: a title in an AIFF file - in place into the JUNK, then a track the text cannot hold as a rebuild with a new ID3 chunk; the sound data is byte-identical",
          "[save-api][aiff]") {
    namespace rb = testsupport::riffb;
    const Bytes original = rb::file(rb::Form::Aiff, {rb::comm(2, 100, 16, 44100), rb::text("NAME", "Old"), rb::Chunk{"JUNK", Bytes(200), {}},
                                                     rb::ssnd(rb::pcm_payload(100, 2, 16, true, true))});
    Disk d(original, "song.aiff");
    const Bytes data = aiffwrite::payload(original, *aiffwrite::find(aiffwrite::parse_form(original), "SSND"));

    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    CHECK(field(h, AG4_FIELD_TITLE) == "Old");
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "New", nullptr) == AG4_OK);
    ag4_save_report report = fresh_report();
    REQUIRE(ag4_save_changes(h.file, nullptr, &report, nullptr) == AG4_OK);
    CHECK(report.strategy == AG4_SAVE_IN_PLACE);
    CHECK(field(h, AG4_FIELD_TITLE) == "New");
    CHECK(d.contents().size() == original.size());
    {
        const Bytes now = d.contents();
        const aiffwrite::Form form = aiffwrite::parse_form(now);
        CHECK(aiffwrite::payload(now, *aiffwrite::find(form, "SSND")) == data);
    }

    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TRACK, "7", nullptr) == AG4_OK);
    report = fresh_report();
    REQUIRE(ag4_save_changes(h.file, nullptr, &report, nullptr) == AG4_OK);
    CHECK(report.strategy == AG4_SAVE_REBUILD);
    const Bytes now = d.contents();
    const aiffwrite::Form form = aiffwrite::parse_form(now);
    CHECK(form.size == now.size() - 8);
    CHECK(aiffwrite::find(form, "ID3 ") != nullptr);
    CHECK(aiffwrite::payload(now, *aiffwrite::find(form, "SSND")) == data);

    Handle again;
    REQUIRE(open(again, d.path) == AG4_OK);
    CHECK(field(again, AG4_FIELD_TRACK) == "7");
    CHECK(field(again, AG4_FIELD_TITLE) == "New");
}

TEST_CASE("save api: a Müller in a file without text chunks creates an ID3 chunk, with no warning", "[save-api][aiff]") {
    namespace rb = testsupport::riffb;
    const Bytes original = rb::file(rb::Form::Aiff, {rb::comm(2, 100, 16, 44100), rb::ssnd(rb::pcm_payload(100, 2, 16, true, true))});
    Disk d(original, "song.aiff");
    const Bytes data = aiffwrite::payload(original, *aiffwrite::find(aiffwrite::parse_form(original), "SSND"));

    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "M\xC3\xBCller", nullptr) == AG4_OK);
    ag4_save_report report = fresh_report();
    ag4_error* err = nullptr;
    const ag4_status status = ag4_save_changes(h.file, nullptr, &report, &err);
    INFO(message_of(err));
    REQUIRE(status == AG4_OK);
    CHECK(report.warning_count == 0);
    CHECK(report.strategy == AG4_SAVE_REBUILD);

    const Bytes now = d.contents();
    const aiffwrite::Form form = aiffwrite::parse_form(now);
    CHECK(aiffwrite::find(form, "ID3 ") != nullptr);
    CHECK(aiffwrite::find(form, "NAME") == nullptr);
    CHECK(aiffwrite::payload(now, *aiffwrite::find(form, "SSND")) == data);
    Handle again;
    REQUIRE(open(again, d.path) == AG4_OK);
    CHECK(field(again, AG4_FIELD_TITLE) == "M\xC3\xBCller");
}

TEST_CASE("save api: the saved AIFF-C keeps FVER", "[save-api][aiff]") {
    namespace rb = testsupport::riffb;
    const Bytes original = rb::file(rb::Form::Aifc, {rb::fver(), rb::comm_c(2, 100, 16, 44100, "NONE", "none"), rb::text("NAME", "Old"),
                                                     rb::ssnd(rb::pcm_payload(100, 2, 16, true, true))});
    Disk d(original, "song.aifc");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, std::string(500, 't').c_str(), nullptr) == AG4_OK);
    ag4_save_report report = fresh_report();
    REQUIRE(ag4_save_changes(h.file, nullptr, &report, nullptr) == AG4_OK);
    CHECK(report.strategy == AG4_SAVE_REBUILD);

    const Bytes now = d.contents();
    const aiffwrite::Form form = aiffwrite::parse_form(now);
    CHECK(form.type == "AIFC");
    const aiffwrite::ParsedChunk* fver = aiffwrite::find(form, "FVER");
    REQUIRE(fver != nullptr);
    CHECK(aiffwrite::payload(now, *fver) == aiffwrite::payload(original, *aiffwrite::find(aiffwrite::parse_form(original), "FVER")));
    CHECK(aiffwrite::find(form, "COMM") != nullptr);
    Handle again;
    REQUIRE(open(again, d.path) == AG4_OK);
    CHECK(field(again, AG4_FIELD_TITLE) == std::string(500, 't'));
}

TEST_CASE("save api: a rating goes into an ID3 chunk of an AIFF file, one that is no byte is refused", "[save-api][aiff][rating]") {
    namespace rb = testsupport::riffb;
    const Bytes original = rb::file(rb::Form::Aiff, {rb::comm(2, 100, 16, 44100), rb::text("NAME", "Old"), rb::ssnd(rb::pcm_payload(100, 2, 16, true, true))});
    Disk d(original, "song.aiff");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_RATING, "300", nullptr) == AG4_OK);
    ag4_error* err = nullptr;
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, &err) == AG4_VALUE_NOT_REPRESENTABLE);
    CHECK_FALSE(message_of(err).empty());
    CHECK(d.contents() == original);
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_RATING, "3", nullptr) == AG4_OK);
    CHECK(ag4_save_changes(h.file, nullptr, nullptr, nullptr) >= AG4_OK);
    CHECK(field(h, AG4_FIELD_RATING) == "3");
    CHECK(field(h, AG4_FIELD_TITLE) == "Old");
}

TEST_CASE("save api: a .mp3 file that is RIFF/WAVE with an ID3v2 tag in front is saved through the WAV writer (K1); the form stays byte for byte", "[save-api][wav]") {
    namespace rb = testsupport::riffb;
    const Bytes wave = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::data(rb::pcm_payload(100, 2, 16))});
    Disk d(writecheck::mb::cat({writecheck::id3v2_tag(200), wave}), "song.mp3");
    const Bytes original = d.contents();
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    ag4_error* err = nullptr;
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_TITLE, "x", &err) == AG4_OK);
    const ag4_status save_status = ag4_save_changes(h.file, nullptr, nullptr, &err);
    INFO(message_of(err));
    CHECK(save_status == AG4_OK);
    const Bytes now = d.contents();
    CHECK(now.size() == original.size());   // the title fits the 200 bytes of the front tag
    CHECK(writecheck::slice(now, 200, wave.size()) == wave);
    Handle again;
    REQUIRE(open(again, d.path) == AG4_OK);
    CHECK(field(again, AG4_FIELD_TITLE) == "x");
}

TEST_CASE("save api: a FLAC field with an alias is written under its canonical name and the alias is gone", "[save-api][flac]") {
    Disk d(flacwrite::flac_stream({fb::vorbis_comment("ref", {"YEAR=1999"}), fb::padding(300)}), "song.flac");
    Handle h;
    REQUIRE(open(h, d.path) == AG4_OK);
    CHECK(field(h, AG4_FIELD_YEAR) == "1999");
    REQUIRE(ag4_set_field(h.file, AG4_FIELD_YEAR, "2020", nullptr) == AG4_OK);
    REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);

    Handle again;
    REQUIRE(open(again, d.path) == AG4_OK);
    CHECK(field(again, AG4_FIELD_YEAR) == "2020");
    const Bytes now = d.contents();
    const std::string text(reinterpret_cast<const char*>(now.data()), now.size());
    CHECK(text.find("YEAR=") == std::string::npos);
}

TEST_CASE("save api: Year \"\" on a full TDRC leaves Year and Date empty in an MP3, an AIFF and a WAV file (G3)", "[save-api][aiff][wav]") {
    namespace rb = testsupport::riffb;
    namespace ib = id3v2_builder;
    Bytes body = ib::b({3});
    ib::put(body, ib::text("2001-02-03"));
    const Bytes frames = ib::frame("TDRC", body, 0, 4);
    const Bytes tag = ib::tag_bytes(4, 0, frames, 2048);
    const Bytes mp3_file = [&] {
        Bytes b = tag;
        const Bytes audio = writecheck::audio_10000();
        b.insert(b.end(), audio.begin(), audio.end());
        return b;
    }();
    const Bytes aiff_file = rb::file(rb::Form::Aiff, {rb::comm(2, 100, 16, 44100), rb::id3(tag, true), rb::ssnd(rb::pcm_payload(100, 2, 16, true, true))});
    const Bytes wav_file = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::id3(tag), rb::data(rb::pcm_payload(100, 2, 16))});
    const std::pair<const Bytes*, const char*> files[] = {{&mp3_file, "song.mp3"}, {&aiff_file, "song.aiff"}, {&wav_file, "song.wav"}};
    for (const auto& [bytes, name] : files) {
        CAPTURE(name);
        Disk d(*bytes, name);
        Handle h;
        REQUIRE(open(h, d.path) == AG4_OK);
        CHECK(field(h, AG4_FIELD_YEAR) == "2001");
        REQUIRE(ag4_set_field(h.file, AG4_FIELD_YEAR, "", nullptr) == AG4_OK);
        REQUIRE(ag4_save_changes(h.file, nullptr, nullptr, nullptr) == AG4_OK);
        Handle again;
        REQUIRE(open(again, d.path) == AG4_OK);
        CHECK(field(again, AG4_FIELD_YEAR) == kNotFound);
        CHECK(field(again, AG4_FIELD_DATE) == kNotFound);
    }
}
