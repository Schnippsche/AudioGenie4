// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "ag4/ag4.h"
#include "io/artifacts.hpp"
#include "io/native_vfs.hpp"
#include "support/matrix.hpp"
#include "support/tempdir.hpp"
#include "testing/injecting_vfs.hpp"
#include "testing/simfs.hpp"

#include <set>
#include <string>

using namespace ag4;

namespace {

template <class F>
ag4_status status_of(F&& f) {
    try {
        f();
    } catch (const Failure& x) {
        return x.status();
    }
    return AG4_OK;
}

SimFs fs_with(std::initializer_list<std::pair<const char*, int>> files) {
    SimFs fs;
    fs.mkdir("/m");
    for (const auto& [name, seed] : files) fs.put_file(std::string("/m/") + name, testsupport::pattern(32, static_cast<uint32_t>(seed)));
    return fs;
}

std::vector<std::string> names(SimFs& fs) {
    return fs.list("/m");
}

}  // namespace

TEST_CASE("artifact names: build and parse") {
    CHECK(artifact_name("a.mp3", ArtifactKind::Temp, "0123456789abcdef") == ".a.mp3.ag4-0123456789abcdef.tmp");
    CHECK(artifact_name("a.mp3", ArtifactKind::Backup, "00ff") == ".a.mp3.ag4-00ff.bak");
    const auto t = parse_artifact(".a.mp3.ag4-0123456789abcdef.tmp");
    REQUIRE(t.has_value());
    CHECK(t->original == "a.mp3");
    CHECK(t->kind == ArtifactKind::Temp);
    CHECK(t->token == "0123456789abcdef");
    const auto backup = parse_artifact(".a.mp3.ag4-00ff.bak");
    REQUIRE(backup.has_value());
    CHECK(backup->kind == ArtifactKind::Backup);
    // an original that contains the marker itself: the last marker counts
    const auto marker_inside = parse_artifact(".x.ag4-y.mp3.ag4-00ff.tmp");
    REQUIRE(marker_inside.has_value());
    CHECK(marker_inside->original == "x.ag4-y.mp3");
    // names that are not ours
    for (const char* n : {"a.mp3", ".a.mp3", ".a.ag4-.tmp", ".a.ag4-XYZ.tmp", ".ag4-00ff.tmp", ".a.ag4-00ff.txt", "a.ag4-00ff.tmp", ".a.ag4-00ff", ""})
        CHECK_FALSE(parse_artifact(n).has_value());
    // non-ASCII originals survive
    const std::string utf = "K\xC3\xBCnstler \xF0\x9F\x8E\xB5.flac";
    const auto utf_back = parse_artifact(artifact_name(utf, ArtifactKind::Temp, "00ff"));
    REQUIRE(utf_back.has_value());
    CHECK(utf_back->original == utf);
    // the token has at most 32 characters
    CHECK(parse_artifact(".a.ag4-" + std::string(32, 'a') + ".tmp").has_value());
    CHECK_FALSE(parse_artifact(".a.ag4-" + std::string(33, 'a') + ".tmp").has_value());
}

TEST_CASE("random_tokens: 16 hex digits, not repeated") {
    auto tokens = random_tokens();
    std::set<std::string> seen;
    for (int i = 0; i < 1000; ++i) {
        const std::string t = tokens();
        REQUIRE(t.size() == 16);
        REQUIRE(t.find_first_not_of("0123456789abcdef") == std::string::npos);
        seen.insert(t);
    }
    CHECK(seen.size() == 1000);
}

TEST_CASE("create_temp: retries a name that exists, returns an exclusive file") {
    SimFs fs = fs_with({{"a.mp3", 1}, {".a.mp3.ag4-aaaa.tmp", 2}});
    int n = 0;
    const TokenGenerator tokens = [&] { return n++ == 0 ? std::string("aaaa") : std::string("bbbb"); };
    TempFile t = create_temp(fs, "/m", "a.mp3", tokens);
    CHECK(t.path == "/m/.a.mp3.ag4-bbbb.tmp");
    CHECK(t.file->size() == 0);
    CHECK(n == 2);
    // the token source never gives a free name: a clean failure after 16 tries
    int tries = 0;
    const TokenGenerator stuck = [&] {
        ++tries;
        return std::string("aaaa");
    };
    CHECK(status_of([&] { create_temp(fs, "/m", "a.mp3", stuck); }) == AG4_IO_ERROR);
    CHECK(tries == 16);
}

TEST_CASE("create_temp: an error that is not a collision is not retried") {
    SimFs fs = fs_with({{"a.mp3", 1}});
    InjectingVfs injecting(fs, Plan{1, FaultKind::Error, AG4_IO_ERROR});  // the first call, create_exclusive, fails without a file existing
    int tries = 0;
    const TokenGenerator tokens = [&] {
        ++tries;
        return std::string("aaaa");
    };
    CHECK(status_of([&] { create_temp(injecting, "/m", "a.mp3", tokens); }) == AG4_IO_ERROR);
    CHECK(tries == 1);
    CHECK(names(fs) == std::vector<std::string>({"a.mp3"}));
}

TEST_CASE("recover_directory: temp next to an intact original goes") {
    SimFs fs = fs_with({{"a.mp3", 1}, {".a.mp3.ag4-00ff.tmp", 2}});
    const RecoverReport r = recover_directory(fs, "/m");
    CHECK(names(fs) == std::vector<std::string>({"a.mp3"}));
    CHECK(r.removed == std::vector<std::string>({".a.mp3.ag4-00ff.tmp"}));
    CHECK(r.kept.empty());
    // twice is the same
    const RecoverReport again = recover_directory(fs, "/m");
    CHECK(again.removed.empty());
    CHECK(names(fs) == std::vector<std::string>({"a.mp3"}));
}

TEST_CASE("recover_directory: a backup without its original is renamed back, the temp then goes") {
    SimFs fs = fs_with({{".a.mp3.ag4-00ff.bak", 1}, {".a.mp3.ag4-00ff.tmp", 2}});
    const RecoverReport r = recover_directory(fs, "/m");
    CHECK(names(fs) == std::vector<std::string>({"a.mp3"}));
    CHECK(fs.contents("/m/a.mp3") == testsupport::pattern(32, 1));  // the ORIGINAL data, not the half written new file
    CHECK(r.restored == std::vector<std::string>({".a.mp3.ag4-00ff.bak -> a.mp3"}));
    CHECK(r.removed == std::vector<std::string>({".a.mp3.ag4-00ff.tmp"}));
}

TEST_CASE("recover_directory: nothing is deleted that may be the only copy") {
    SECTION("the original is not intact") {
        SimFs fs = fs_with({{"a.mp3", 1}, {".a.mp3.ag4-00ff.tmp", 2}});
        const IntactCheck nothing_is_intact = [](Vfs&, const Path&) { return false; };
        const RecoverReport r = recover_directory(fs, "/m", nothing_is_intact);
        CHECK(names(fs).size() == 2);
        REQUIRE(r.kept.size() == 1);
        CHECK(r.kept[0].find(".a.mp3.ag4-00ff.tmp: ") == 0);
    }
    SECTION("a temp file without any original") {
        SimFs fs = fs_with({{".a.mp3.ag4-00ff.tmp", 2}});
        const RecoverReport r = recover_directory(fs, "/m");
        CHECK(names(fs) == std::vector<std::string>({".a.mp3.ag4-00ff.tmp"}));
        CHECK(r.kept.size() == 1);
    }
    SECTION("two backups of one missing original are ambiguous") {
        SimFs fs = fs_with({{".a.mp3.ag4-0001.bak", 1}, {".a.mp3.ag4-0002.bak", 2}});
        const RecoverReport r = recover_directory(fs, "/m");
        CHECK(names(fs).size() == 2);
        CHECK(r.kept.size() == 2);
        CHECK(r.restored.empty());
    }
    SECTION("a backup that is not intact is not renamed back") {
        SimFs fs = fs_with({{".a.mp3.ag4-00ff.bak", 1}});
        const IntactCheck nothing_is_intact = [](Vfs&, const Path&) { return false; };
        const RecoverReport r = recover_directory(fs, "/m", nothing_is_intact);
        CHECK(names(fs) == std::vector<std::string>({".a.mp3.ag4-00ff.bak"}));
        CHECK(r.kept.size() == 1);
    }
    SECTION("an empty file is not an intact original under the default check") {
        SimFs fs;
        fs.mkdir("/m");
        fs.put_file("/m/a.mp3", {});
        fs.put_file("/m/.a.mp3.ag4-00ff.tmp", testsupport::pattern(32, 2));
        recover_directory(fs, "/m");
        CHECK(names(fs).size() == 2);
    }
}

TEST_CASE("recover_directory: unrelated files are left alone, other originals are independent") {
    SimFs fs = fs_with({{"a.mp3", 1}, {"b.mp3", 1}, {"readme.txt", 3}, {".hidden", 3}, {".b.mp3.ag4-00ff.tmp", 2}});
    recover_directory(fs, "/m");
    CHECK(names(fs) == std::vector<std::string>({".hidden", "a.mp3", "b.mp3", "readme.txt"}));
}

TEST_CASE("a name without room for the temporary suffix fails before anything is written", "[fs]") {
    for (const testsupport::Root& root : testsupport::matrix_roots()) {
        DYNAMIC_SECTION(testsupport::label_of(root)) {
            testsupport::ScopedDir dir(root);
            auto vfs = make_native_vfs();
            const std::string base = testsupport::utf8(dir.path());
            const std::string name(250, 'n');  // 250 + 26 > 255
            CHECK(status_of([&] { create_temp(*vfs, base, name); }) == AG4_INVALID_ARGUMENT);
            CHECK(vfs->list(base).empty());
        }
    }
}

TEST_CASE("recover_directory on the real file systems", "[fs]") {
    for (const testsupport::Root& root : testsupport::matrix_roots()) {
        DYNAMIC_SECTION(testsupport::label_of(root)) {
            testsupport::ScopedDir dir(root);
            auto vfs = make_native_vfs();
            const std::string base = testsupport::utf8(dir.path());
            testsupport::write_file(base + "/a.mp3", testsupport::pattern(32, 1));
            testsupport::write_file(base + "/.a.mp3.ag4-00ff.tmp", testsupport::pattern(32, 2));
            testsupport::write_file(base + "/.b.mp3.ag4-00ff.bak", testsupport::pattern(32, 3));
            const RecoverReport r = recover_directory(*vfs, base);
            CHECK(vfs->list(base) == std::vector<std::string>({"a.mp3", "b.mp3"}));
            CHECK(r.restored.size() == 1);
            CHECK(r.removed.size() == 1);
        }
    }
}

TEST_CASE("create_temp on the real file systems: exclusive, owner only, next to the original", "[fs]") {
    for (const testsupport::Root& root : testsupport::matrix_roots()) {
        DYNAMIC_SECTION(testsupport::label_of(root)) {
            testsupport::ScopedDir dir(root);
            auto vfs = make_native_vfs();
            const std::string base = testsupport::utf8(dir.path());
            testsupport::write_file(base + "/a.mp3", testsupport::pattern(8, 1));
            TempFile one = create_temp(*vfs, base, "a.mp3");
            TempFile two = create_temp(*vfs, base, "a.mp3");
            CHECK(one.path != two.path);
            const auto parsed = parse_artifact(one.path.substr(base.size() + 1));
            REQUIRE(parsed.has_value());
            CHECK(parsed->original == "a.mp3");
            one.file->write_at(0, testsupport::pattern(8, 2));
            one.file.reset();
            two.file.reset();
            CHECK(vfs->list(base).size() == 3);
            recover_directory(*vfs, base);
            CHECK(vfs->list(base) == std::vector<std::string>({"a.mp3"}));
        }
    }
}

TEST_CASE("ag4_recover: the C function repairs a directory and reports what it kept", "[fs]") {
    testsupport::TempDir dir;
    const std::string base = testsupport::utf8(dir.path());
    testsupport::write_file(base + "/a.mp3", testsupport::pattern(32, 1));
    testsupport::write_file(base + "/.a.mp3.ag4-00ff.tmp", testsupport::pattern(32, 2));
    CHECK(ag4_recover(base.c_str(), nullptr, nullptr) == AG4_OK);
    CHECK(std::filesystem::exists(dir.path() / "a.mp3"));
    CHECK_FALSE(std::filesystem::exists(dir.path() / ".a.mp3.ag4-00ff.tmp"));
    testsupport::write_file(base + "/.c.mp3.ag4-00ff.tmp", testsupport::pattern(32, 2));  // no original: kept
    ag4_error* e = nullptr;
    CHECK(ag4_recover(base.c_str(), nullptr, &e) == AG4_OK_WITH_WARNINGS);
    REQUIRE(e != nullptr);
    char buffer[256] = {};
    int32_t needed = 0;
    CHECK(ag4_error_warning(e, 0, buffer, sizeof buffer, &needed) == AG4_OK);
    CHECK(std::string(buffer).find(".c.mp3.ag4-00ff.tmp") == 0);
    ag4_error_free(e);
    CHECK(std::filesystem::exists(dir.path() / ".c.mp3.ag4-00ff.tmp"));
    CHECK(ag4_recover(nullptr, nullptr, nullptr) == AG4_INVALID_ARGUMENT);
}
