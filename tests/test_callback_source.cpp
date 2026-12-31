// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "io/callback_source.hpp"
#include "io/source.hpp"
#include "support/tempdir.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

struct Stream {
    std::vector<std::byte> data;
    int32_t max_per_call = INT32_MAX;  // a stream that returns less than asked
    int32_t read_result = 0;           // if not 0: returned instead of the real result (hostile callbacks)
    bool use_size_override = false;
    int64_t size_override = 0;
    ag4_status size_status = AG4_OK;
    std::atomic<int> calls{0};
};

ag4_status AG4_CALL stream_size(void* user, int64_t* out) {
    auto* s = static_cast<Stream*>(user);
    if (s->size_status != AG4_OK) return s->size_status;
    *out = s->use_size_override ? s->size_override : static_cast<int64_t>(s->data.size());
    return AG4_OK;
}

int32_t AG4_CALL stream_read(void* user, int64_t offset, uint8_t* buf, int32_t length) {
    auto* s = static_cast<Stream*>(user);
    ++s->calls;
    if (s->read_result != 0) return s->read_result;
    if (offset < 0 || offset >= static_cast<int64_t>(s->data.size())) return 0;
    const int64_t n = std::min<int64_t>({length, static_cast<int64_t>(s->max_per_call), static_cast<int64_t>(s->data.size()) - offset});
    std::memcpy(buf, s->data.data() + offset, static_cast<size_t>(n));
    return static_cast<int32_t>(n);
}

ag4_io io_for(Stream& s, const char* hint = nullptr) {
    ag4_io io{};
    io.struct_size = sizeof io;
    io.user = &s;
    io.size = &stream_size;
    io.read_at = &stream_read;
    io.extension_hint = hint;
    return io;
}

template <class F>
ag4::Failure failure_of(F&& f) {
    try {
        f();
    } catch (const ag4::Failure& x) {
        return x;
    }
    FAIL("no Failure was thrown");
    throw std::logic_error("unreachable");
}

}  // namespace

TEST_CASE("CallbackSource: size, reads, end of stream and the extension hint") {
    Stream s;
    s.data = testsupport::pattern(1000);
    const ag4_io io = io_for(s, ".mp3");
    const ag4::CallbackSource src(io);
    CHECK(src.size() == 1000);
    CHECK(src.extension_hint() == ".mp3");

    std::vector<std::byte> buf(100);
    CHECK(src.read_at(200, buf) == 100);
    CHECK(std::equal(buf.begin(), buf.end(), s.data.begin() + 200));
    CHECK(src.read_at(950, buf) == 50);
    CHECK(src.read_at(1000, buf) == 0);
    CHECK(src.read_at(5000, buf) == 0);
    CHECK(src.read_at(0, std::span<std::byte>()) == 0);
}

TEST_CASE("CallbackSource: no hint means an empty hint; the hint is copied") {
    Stream s;
    std::string hint = ".flac";
    const ag4_io io = io_for(s, hint.c_str());
    const ag4::CallbackSource src(io);
    hint = "xxxxx";  // the callback owner may reuse its memory
    CHECK(src.extension_hint() == ".flac");

    const ag4_io none = io_for(s, nullptr);
    CHECK(ag4::CallbackSource(none).extension_hint().empty());
}

TEST_CASE("CallbackSource: a stream that returns fewer bytes than asked is read in a loop") {
    Stream s;
    s.data = testsupport::pattern(1000);
    s.max_per_call = 7;
    const ag4_io io = io_for(s);
    const ag4::CallbackSource src(io);
    std::vector<std::byte> buf(100);
    CHECK(src.read_at(10, buf) == 100);
    CHECK(std::equal(buf.begin(), buf.end(), s.data.begin() + 10));
    CHECK(s.calls >= 15);
}

TEST_CASE("CallbackSource: the size callback is called once, then the size is fixed") {
    Stream s;
    s.data = testsupport::pattern(100);
    const ag4_io io = io_for(s);
    const ag4::CallbackSource src(io);
    s.data.resize(50);  // the stream shrinks behind the library's back
    CHECK(src.size() == 100);
    std::vector<std::byte> buf(100);
    CHECK(src.read_at(0, buf) == 50);  // short: the caller (read_exact) decides that this is Truncated
}

TEST_CASE("CallbackSource: invalid structures are refused") {
    Stream s;
    ag4_io io = io_for(s);
    io.struct_size = 8;
    CHECK(failure_of([&] { (void)ag4::CallbackSource(io); }).status() == AG4_INVALID_ARGUMENT);
    io = io_for(s);
    io.size = nullptr;
    CHECK(failure_of([&] { (void)ag4::CallbackSource(io); }).status() == AG4_INVALID_ARGUMENT);
    io = io_for(s);
    io.read_at = nullptr;
    CHECK(failure_of([&] { (void)ag4::CallbackSource(io); }).status() == AG4_INVALID_ARGUMENT);
}

TEST_CASE("CallbackSource: a failing or lying size callback") {
    Stream s;
    s.size_status = AG4_ACCESS_DENIED;
    ag4_io io = io_for(s);
    CHECK(failure_of([&] { (void)ag4::CallbackSource(io); }).status() == AG4_ACCESS_DENIED);

    s.size_status = -12345;  // not an AG4 status
    CHECK(failure_of([&] { (void)ag4::CallbackSource(io); }).status() == AG4_IO_ERROR);

    s.size_status = AG4_OK;
    s.use_size_override = true;
    s.size_override = -5;  // a negative size
    CHECK(failure_of([&] { (void)ag4::CallbackSource(io); }).status() == AG4_IO_ERROR);
}

TEST_CASE("CallbackSource: hostile read callbacks cannot make the library read outside its buffer") {
    Stream s;
    s.data = testsupport::pattern(1000);
    const ag4_io io = io_for(s);
    const ag4::CallbackSource src(io);
    std::vector<std::byte> buf(100);

    s.read_result = 101;  // more than the 100 bytes that were asked for
    const ag4::Failure over = failure_of([&] { (void)src.read_at(0, buf); });
    CHECK(over.status() == AG4_IO_ERROR);
    CHECK(std::string(over.what()) == "read callback returned more bytes than requested");

    s.read_result = AG4_WRITE_FAILED;  // a negative AG4 status is passed on, with the position
    const ag4::Failure neg = failure_of([&] { (void)src.read_at(40, buf); });
    CHECK(neg.status() == AG4_WRITE_FAILED);
    CHECK(neg.position() == 40);

    s.read_result = -777;  // unknown negative value
    CHECK(failure_of([&] { (void)src.read_at(0, buf); }).status() == AG4_IO_ERROR);

    s.read_result = INT32_MAX;
    CHECK(failure_of([&] { (void)src.read_at(0, buf); }).status() == AG4_IO_ERROR);
}

TEST_CASE("CallbackSource: composes with read_exact and read_bounded") {
    Stream s;
    s.data = testsupport::pattern(1000);
    const ag4_io io = io_for(s);
    const ag4::CallbackSource src(io);
    std::vector<std::byte> buf(10);
    CHECK_NOTHROW(ag4::read_exact(src, 990, buf));
    CHECK(failure_of([&] { ag4::read_exact(src, 995, buf); }).status() == AG4_TRUNCATED);
    CHECK(ag4::read_bounded(src, 100, 50, "x", 100).data.size() == 50);
}

TEST_CASE("CallbackSource: many threads read at once (the callbacks are required to allow it)") {
    Stream s;
    s.data = testsupport::pattern(1 << 20);
    const ag4_io io = io_for(s);
    const ag4::CallbackSource src(io);
    std::atomic<int> mismatches{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&, t] {
            std::vector<std::byte> buf(4096);
            for (int i = 0; i < 1000; ++i) {
                const uint64_t offset = static_cast<uint64_t>((i * 7919 + t * 104729) % (s.data.size() - buf.size()));
                if (src.read_at(offset, buf) != buf.size() || !std::equal(buf.begin(), buf.end(), s.data.begin() + static_cast<std::ptrdiff_t>(offset))) ++mismatches;
            }
        });
    }
    for (std::thread& th : threads) th.join();
    CHECK(mismatches == 0);
}
