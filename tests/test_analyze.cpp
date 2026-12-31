// SPDX-License-Identifier: LGPL-2.1-or-later
// The analysis behind ag4_open (probe, reader, identity from the bytes read anyway), the reopen with the identity check of concept 4.4, and
// the publication of lazy values (concept 4.2).
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "config/values.hpp"
#include "formats/mpeg_reader.hpp"
#include "io/source.hpp"
#include "session/analyze.hpp"
#include "session/lazy.hpp"
#include "support/memory_io.hpp"
#include "support/mpeg_builder.hpp"
#include "support/tempdir.hpp"

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace ag4;
using namespace testsupport;
namespace mb = testsupport::mpegb;

namespace {

std::vector<std::byte> fixture(const std::string& name) {
    std::ifstream in(std::string(AG4_TEST_DATA_DIR) + "/mp3/" + name, std::ios::binary);
    REQUIRE(in);
    const std::vector<char> c((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::byte> b;
    for (char x : c) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(x)));
    return b;
}

ag4_status status_of(const std::function<void()>& f) {
    try {
        f();
    } catch (const Failure& e) {
        return e.status();
    }
    return AG4_OK;
}

}  // namespace

TEST_CASE("analyze: a file gives the model of the MPEG reader and its identity") {
    TempDir dir;
    const auto path = dir.path() / "with_cover.mp3";
    const auto bytes = fixture("with_cover.mp3");
    write_file(path, bytes);
    const auto file = analyze(make_source_spec(utf8(path).c_str(), nullptr), ConfigValues{});
    MemorySource mem(bytes);
    const FileModel expected = read_mpeg_audio(mem, ReaderOptions{});
    CHECK(file->model.audio.samples == expected.audio.samples);
    CHECK(file->model.tags.size() == expected.tags.size());
    CHECK(file->model.pictures.size() == 1);
    CHECK(file->model.format.container == Container::MpegAudio);
    CHECK(file->identity.stat.size == bytes.size());
    CHECK(file->identity.sample != 0);
    CHECK(file->access.state() == FileState::Analyzed);
    CHECK(file->source.extension_hint == "mp3");
}

TEST_CASE("analyze: the options of the configuration reach the reader") {
    MemoryStream s;
    s.data = mb::cat({mb::cbr(40, mb::FrameSpec{}), [] {
                          auto v1 = mb::id3v1();
                          v1[3] = std::byte{0x80};   // the first byte of the title
                          return v1;
                      }()});
    ConfigValues latin1;
    latin1.set_int(AG4_OPT_TEXT_FALLBACK, AG4_TEXT_FALLBACK_LATIN1);
    const ag4_io io = memory_io(s, "mp3");
    const auto a = analyze(make_source_spec(nullptr, &io), ConfigValues{});
    const auto b = analyze(make_source_spec(nullptr, &io), latin1);
    REQUIRE(!a->model.tags.empty());
    CHECK(a->model.tags[0].items.at(0).texts.at(0).substr(0, 3) == "\xE2\x82\xAC");   // Windows-1252: U+20AC
    CHECK(b->model.tags[0].items.at(0).texts.at(0).substr(0, 2) == "\xC2\x80");       // Latin-1: U+0080
}

TEST_CASE("analyze: ExactFrameScan of the configuration reaches the reader") {
    MemoryStream s;
    s.data = mb::cbr(400, mb::FrameSpec{});   // no header: the number of frames is estimated from the size
    const ag4_io io = memory_io(s, "mp3");
    ConfigValues exact;
    exact.set_int(AG4_OPT_EXACT_FRAME_SCAN, 1);
    CHECK_FALSE(analyze(make_source_spec(nullptr, &io), ConfigValues{})->model.audio.samples_exact);
    CHECK(analyze(make_source_spec(nullptr, &io), exact)->model.audio.samples_exact);
}

TEST_CASE("analyze: the identity costs no read of its own") {
    // the content sample comes from the blocks the probe and the reader read: the same read calls as the reader alone
    MemoryStream s;
    s.data = fixture("tagged.mp3");
    const ag4_io io = memory_io(s, "mp3");
    (void)analyze(make_source_spec(nullptr, &io), ConfigValues{});
    MemorySource mem(s.data);
    CountingSource counting(mem);
    (void)read_mpeg_audio(counting, ReaderOptions{});
    CHECK(s.reads.load() == static_cast<int>(counting.calls()));
}

TEST_CASE("analyze: a format without a reader is UnsupportedFormat, the input is checked") {
    MemoryStream s;
    s.data = mb::cat({mb::text("TTA2"), mb::cbr(40, mb::FrameSpec{})});   // a unique signature wins, even with MPEG frames behind it
    const ag4_io io = memory_io(s, "flac");
    CHECK(status_of([&] { (void)analyze(make_source_spec(nullptr, &io), ConfigValues{}); }) == AG4_UNSUPPORTED_FORMAT);
    CHECK(status_of([&] { (void)make_source_spec(nullptr, nullptr); }) == AG4_INVALID_ARGUMENT);
    // version 1 of ag4_io ends with extension_hint: one byte less is refused, exactly that much is enough
    constexpr int32_t kVersion1 = static_cast<int32_t>(offsetof(ag4_io, extension_hint) + sizeof(io.extension_hint));
    ag4_io small = io;
    small.struct_size = kVersion1 - 1;
    CHECK(status_of([&] { (void)make_source_spec(nullptr, &small); }) == AG4_INVALID_ARGUMENT);
    small.struct_size = kVersion1;
    CHECK(status_of([&] { (void)make_source_spec(nullptr, &small); }) == AG4_OK);
    // the extension hint is copied: the application's string may go away
    std::string hint = "mp3";
    ag4_io hinted = io;
    hinted.extension_hint = hint.c_str();
    const SourceSpec spec = make_source_spec(nullptr, &hinted);
    hint = "xxxxxxxx";
    CHECK(spec.extension_hint == "mp3");
    CHECK(spec.io->extension_hint == nullptr);
}

TEST_CASE("reopen: an unchanged file is read again, a changed one makes the handle Invalid") {
    TempDir dir;
    const auto path = dir.path() / "a.mp3";
    const auto bytes = fixture("tagged.mp3");
    write_file(path, bytes);
    SECTION("unchanged") {
        const auto file = analyze(make_source_spec(utf8(path).c_str(), nullptr), ConfigValues{});
        const auto src = reopen(*file);
        CHECK(src->size() == bytes.size());
        CHECK(file->access.state() == FileState::Analyzed);
    }
    SECTION("a byte more") {
        const auto file = analyze(make_source_spec(utf8(path).c_str(), nullptr), ConfigValues{});
        auto longer = bytes;
        longer.push_back(std::byte{0});
        write_file(path, longer);
        CHECK(status_of([&] { (void)reopen(*file); }) == AG4_FILE_CHANGED);
        CHECK(file->access.state() == FileState::Invalid);
    }
    SECTION("gone") {
        const auto file = analyze(make_source_spec(utf8(path).c_str(), nullptr), ConfigValues{});
        std::filesystem::remove(path);
        CHECK(status_of([&] { (void)reopen(*file); }) == AG4_FILE_CHANGED);
        CHECK(file->access.state() == FileState::Invalid);
    }
}

TEST_CASE("reopen: custom I/O whose bytes or size changed makes the handle Invalid") {
    MemoryStream s;
    s.data = fixture("tagged.mp3");
    const ag4_io io = memory_io(s, "mp3");
    {
        const auto file = analyze(make_source_spec(nullptr, &io), ConfigValues{});
        CHECK(reopen(*file)->size() == s.data.size());
        s.data[5] ^= std::byte{1};   // same size, another byte in the head: only the content sample sees it
        CHECK(status_of([&] { (void)reopen(*file); }) == AG4_FILE_CHANGED);
        CHECK(file->access.state() == FileState::Invalid);
        s.data[5] ^= std::byte{1};
    }
    {
        const auto file = analyze(make_source_spec(nullptr, &io), ConfigValues{});
        s.data.push_back(std::byte{0});
        CHECK(status_of([&] { (void)reopen(*file); }) == AG4_FILE_CHANGED);
    }
}

TEST_CASE("Lazy: computed once for all threads, a failure is not published") {
    Lazy<std::vector<int>> lazy;
    std::atomic<int> computed{0};
    CHECK(lazy.peek() == nullptr);
    std::vector<std::thread> threads;
    std::vector<const std::vector<int>*> seen(8);
    for (int t = 0; t < 8; ++t)
        threads.emplace_back([&, t] {
            seen[static_cast<size_t>(t)] = &lazy.get([&] {
                ++computed;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                return std::vector<int>{1, 2, 3};
            });
        });
    for (auto& th : threads) th.join();
    CHECK(computed == 1);
    for (const auto* p : seen) CHECK(p == lazy.peek());
    CHECK(*lazy.peek() == std::vector<int>{1, 2, 3});

    Lazy<int> failing;
    int attempts = 0;
    CHECK_THROWS(failing.get([&]() -> int {
        ++attempts;
        throw Failure(AG4_IO_ERROR, "busy");
    }));
    CHECK(failing.peek() == nullptr);
    CHECK(failing.get([&] { return ++attempts; }) == 2);
}
