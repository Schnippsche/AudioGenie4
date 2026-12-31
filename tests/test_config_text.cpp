// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "config/text.hpp"
#include "config/values.hpp"

#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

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

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) lines.push_back(line);
    return lines;
}

bool has_line(const std::string& text, const std::string& line) {
    for (const std::string& l : lines_of(text))
        if (l == line) return true;
    return false;
}

}  // namespace

TEST_CASE("text: save writes a header and one line per option in table order") {
    const std::string text = ag4::save_text(ag4::ConfigValues());
    const auto lines = lines_of(text);
    REQUIRE(lines.size() == ag4::kOptionCount + 2);
    CHECK(lines.back() == "Maps =");   // a saved text takes the lines away that it does not have
    CHECK(lines[0] == "# AudioGenie4 configuration");
    CHECK(lines[1].rfind("MaxTagSize = ", 0) == 0);
    CHECK(has_line(text, "Links = Off"));
    CHECK(has_line(text, "Write = Auto"));
    CHECK(has_line(text, "SyncToDisk = true"));
    CHECK(has_line(text, "ExactFrameScan = false"));
    CHECK(has_line(text, "Id3v2Version = 3"));
    CHECK(has_line(text, "Id3v2Encoding = Utf16"));
    CHECK(has_line(text, "DigestAlgorithm = Md5"));
    CHECK(has_line(text, "MaxPadding = 16777216"));
    CHECK(has_line(text, "LinkBaseDirectory ="));  // empty string: no trailing blank
}

TEST_CASE("text: save then load into a default configuration gives an equal configuration") {
    ag4::ConfigValues a;
    a.set_int(AG4_OPT_MAX_TAG_SIZE, 123456);
    a.set_int(AG4_OPT_LINKS, AG4_LINKS_LOCAL_FILES);
    a.set_string(AG4_OPT_LINK_BASE_DIRECTORY, "D:\\My Music\\Covers");
    a.set_int(AG4_OPT_ID3V2_VERSION, 4);
    a.set_int(AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_UTF8);
    a.set_int(AG4_OPT_SYNC_TO_DISK, 0);
    a.set_int(AG4_OPT_WRITE, AG4_WRITE_IN_PLACE_ONLY);
    a.set_int(AG4_OPT_DIGEST_ALGORITHM, AG4_DIGEST_XXHASH3_128);
    a.set_int(AG4_OPT_LOG_LEVEL, AG4_LOG_DEBUG);
    a.set_int(AG4_OPT_BATCH_THREADS, 12);

    ag4::ConfigValues b;
    CHECK(ag4::load_text(b, ag4::save_text(a)).empty());
    CHECK(a == b);
}

TEST_CASE("text: comments, blank lines, CRLF, blanks and tabs around key and value") {
    ag4::ConfigValues v;
    const std::string text =
        "# comment\r\n"
        "; another comment\r\n"
        "\r\n"
        "   BatchThreads\t=  4  \r\n"
        "Write=AlwaysRebuild\n"
        "  # indented comment\n"
        "ExactFrameScan = TRUE\n"
        "SyncToDisk = 0";  // no final line break
    CHECK(ag4::load_text(v, text).empty());
    CHECK(v.get_int(AG4_OPT_BATCH_THREADS) == 4);
    CHECK(v.get_int(AG4_OPT_WRITE) == AG4_WRITE_ALWAYS_REBUILD);
    CHECK(v.get_int(AG4_OPT_EXACT_FRAME_SCAN) == 1);
    CHECK(v.get_int(AG4_OPT_SYNC_TO_DISK) == 0);
}

TEST_CASE("text: a string value is the rest of the line; = inside is kept") {
    ag4::ConfigValues v;
    CHECK(ag4::load_text(v, "LinkBaseDirectory =  /music/a=b c  \n").empty());
    CHECK(v.get_string(AG4_OPT_LINK_BASE_DIRECTORY) == "/music/a=b c");
}

TEST_CASE("text: keys that are not mentioned stay unchanged, the last of a repeated key wins") {
    ag4::ConfigValues v;
    v.set_int(AG4_OPT_BATCH_THREADS, 3);
    CHECK(ag4::load_text(v, "LockTimeoutMs = 10\nLockTimeoutMs = 20\n").empty());
    CHECK(v.get_int(AG4_OPT_LOCK_TIMEOUT_MS) == 20);
    CHECK(v.get_int(AG4_OPT_BATCH_THREADS) == 3);
}

TEST_CASE("text: unknown keys are reported as warnings with their line, the rest is applied") {
    ag4::ConfigValues v;
    const auto warnings = ag4::load_text(v, "BatchThreads = 2\nNoSuchOption = 1\nbatchthreads = 5\nLockTimeoutMs = 7\n");
    REQUIRE(warnings.size() == 2);
    CHECK(warnings[0] == "line 2: unknown key 'NoSuchOption'");
    CHECK(warnings[1] == "line 3: unknown key 'batchthreads'");  // keys are case-sensitive
    CHECK(v.get_int(AG4_OPT_BATCH_THREADS) == 2);
    CHECK(v.get_int(AG4_OPT_LOCK_TIMEOUT_MS) == 7);
}

TEST_CASE("text: a malformed line refuses the whole load") {
    ag4::ConfigValues v;
    const ag4::ConfigValues before = v;
    const ag4::Failure f = failure_of([&] { (void)ag4::load_text(v, "BatchThreads = 2\nthis line has no equals sign\n"); });
    CHECK(f.status() == AG4_INVALID_ARGUMENT);
    CHECK(std::string(f.what()) == "line 2: expected 'key = value'");
    CHECK(v == before);  // BatchThreads = 2 was not applied
}

TEST_CASE("text: bad values name the line, the option and the problem; nothing is applied") {
    const auto message = [](const std::string& text) {
        ag4::ConfigValues v;
        const ag4::ConfigValues before = v;
        const ag4::Failure f = failure_of([&] { (void)ag4::load_text(v, text); });
        CHECK(f.status() == AG4_INVALID_ARGUMENT);
        CHECK(v == before);
        return std::string(f.what());
    };
    CHECK(message("MaxTagSize = 12abc\n") == "line 1: MaxTagSize needs a decimal integer, got '12abc'");
    CHECK(message("\nMaxTagSize =\n") == "line 2: MaxTagSize needs a decimal integer, got ''");
    CHECK(message("MaxTagSize = 99999999999999999999\n") == "line 1: MaxTagSize needs a decimal integer, got '99999999999999999999'");
    CHECK(message("MaxTagSize = 1\n") == "line 1: MaxTagSize must be in 1024..4294967295");
    CHECK(message("SyncToDisk = maybe\n") == "line 1: SyncToDisk needs true or false, got 'maybe'");
    CHECK(message("Write = Sometimes\n") == "line 1: Write needs one of Auto, AlwaysRebuild, InPlaceOnly, got 'Sometimes'");
    CHECK(message("Write = Auto\nWrite = auto\n") ==
          "line 2: Write needs one of Auto, AlwaysRebuild, InPlaceOnly, got 'auto'");  // enum names are case-sensitive
}

TEST_CASE("text: the combination is checked once for the whole text, so the order of lines does not matter") {
    ag4::ConfigValues a;
    CHECK(ag4::load_text(a, "Id3v2Encoding = Utf8\nId3v2Version = 4\n").empty());
    ag4::ConfigValues b;
    CHECK(ag4::load_text(b, "Id3v2Version = 4\nId3v2Encoding = Utf8\n").empty());
    CHECK(a == b);

    ag4::ConfigValues c;
    const ag4::ConfigValues before = c;
    const ag4::Failure f = failure_of([&] { (void)ag4::load_text(c, "Id3v2Version = 3\nId3v2Encoding = Utf8\n"); });
    CHECK(std::string(f.what()) == "Id3v2Encoding Utf8 needs Id3v2Version 4");
    CHECK(c == before);
}

TEST_CASE("text: loading keeps the log sink") {
    ag4::ConfigValues v;
    v.log.fn = reinterpret_cast<ag4_log_fn>(0x1234);
    CHECK(ag4::load_text(v, "BatchThreads = 1\n").empty());
    CHECK(v.log.fn == reinterpret_cast<ag4_log_fn>(0x1234));
}
