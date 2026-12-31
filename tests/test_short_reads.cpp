// SPDX-License-Identifier: LGPL-2.1-or-later
// A file that gives fewer bytes than its size promised, at one read call after the other: a file that another program cuts off while it is read, a network
// file, a stream of the caller.  The reader gives a model or a failure and never looks behind the bytes it got; the ASan builds and the debug iterators watch
// that (found by the MP4 fault sweep of step 8a: read_hdlr took its name behind the end of the buffer).
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "config/values.hpp"
#include "io/source.hpp"
#include "session/analyze.hpp"
#include "support/asf_builder.hpp"
#include "support/matrix.hpp"
#include "support/mp4_vectors.hpp"
#include "support/musepack_vectors.hpp"
#include "support/ogg_builder.hpp"
#include "support/write_checks.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace {

class ShortSource final : public ag4::ByteSource {
public:
    ShortSource(std::span<const std::byte> view, size_t call, size_t part) : view_(view), call_(call), part_(part) {}
    uint64_t size() const override { return view_.size(); }
    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
        if (calls_++ == call_) dst = dst.first(part_ == 0 ? 0 : dst.size() / part_);
        return ag4::MemorySource(view_).read_at(offset, dst);
    }
    size_t calls() const { return calls_; }

private:
    std::span<const std::byte> view_;
    size_t call_, part_;
    mutable size_t calls_ = 0;
};

using Bytes = testsupport::mp4b::Bytes;

// One file of every kind in tests/data/around_audio/vectors.txt, the MP4 files of tests/data/mp4_write/vectors.txt and vectors_8b.txt, one ASF file and the Ogg files of the builder.  With
// AG4_SHORT_READ_DIR=<directory> every file there too (the seeds of fuzz_open, by hand after a change of a reader).
std::vector<Bytes> examples() {
    std::map<std::string, Bytes> kinds;
    std::ifstream in(std::string(AG4_TEST_DATA_DIR) + "/around_audio/vectors.txt", std::ios::binary);
    for (std::string name, kind, hex, line; in >> name; std::getline(in, line)) {
        if (name[0] == '#' || !(in >> kind >> hex)) continue;
        if (Bytes& b = kinds[kind]; b.empty()) b = testsupport::mp4v::unhex(hex);
    }
    std::vector<Bytes> out;
    for (auto& [kind, bytes] : kinds) out.push_back(std::move(bytes));
    for (const auto& [name, bytes] : testsupport::mp4v::vectors().inputs) out.push_back(bytes);
    for (const auto& [name, bytes] : testsupport::mp4v::vectors_8b().inputs) out.push_back(bytes);
    out.push_back(testsupport::asfb::build(testsupport::asfb::FileSpec{}).bytes);
    testsupport::oggb::for_each_example([&](const std::string&, const testsupport::oggb::FileSpec& spec) { out.push_back(testsupport::oggb::build_file(spec).bytes); });
    for (const char* name : {"sv8_chapters_and_tags", "sv8_chapters_no_so", "sv7_gain", "sv7_audio_like_id3v1"}) out.push_back(testsupport::mpcb::file(name));
    if (const std::string directory = testsupport::env_var("AG4_SHORT_READ_DIR"); !directory.empty())
        for (const auto& entry : std::filesystem::directory_iterator(directory)) {
            std::ifstream file(entry.path(), std::ios::binary);
            const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            const auto view = std::as_bytes(std::span(content));
            out.emplace_back(view.begin(), view.end());
        }
    return out;
}

}  // namespace

TEST_CASE("short reads: every format, half of the bytes and none at one read call after the other", "[short-read]") {
    size_t files = 0, reads = 0, refused = 0;
    for (const Bytes& bytes : examples()) {
        CAPTURE(files);
        ++files;
        for (const size_t part : {2u, 0u}) {
            for (size_t call = 0;; ++call) {
                const ShortSource src(bytes, call, part);
                try {
                    const ag4::FileModel m = ag4::read_model(src, "", ag4::ConfigValues(), false);
                    (void)ag4::compute_exact_audio_ranges(src, m, ag4::ConfigValues().limits());
                } catch (const ag4::Failure& e) {
                    CHECK(e.status() != AG4_INTERNAL);
                    ++refused;
                }
                if (src.calls() <= call) break;
                ++reads;
            }
        }
    }
    INFO(files << " files, " << reads << " short reads, " << refused << " refused");
    CHECK(files >= 11);
    CHECK(reads > 500);
}
