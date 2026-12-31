// SPDX-License-Identifier: LGPL-2.1-or-later
// The check of a planned ASF header (step 10, Task 3): every fault that is built into a right file must be found.
#include "catch2/catch_amalgamated.hpp"

#include "formats/asf_object.hpp"
#include "formats/asf_reader.hpp"
#include "io/source.hpp"
#include "support/asf_calls.hpp"
#include "write/asf_tag_plan.hpp"
#include "write/verify_asf.hpp"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

using namespace ag4;
namespace av = testsupport::asfv;
using Bytes = std::vector<std::byte>;

namespace {

ag4_status status_of(const std::function<void()>& run) {
    try {
        run();
    } catch (const Failure& f) {
        return f.status();
    }
    return AG4_OK;
}

uint64_t number(const Bytes& b, size_t at, size_t n) {
    uint64_t v = 0;
    for (size_t i = n; i-- > 0;) v = v << 8 | std::to_integer<uint64_t>(b.at(at + i));
    return v;
}
size_t find(const Bytes& b, const AsfGuid& id) {
    const auto at = std::search(b.begin(), b.end(), id.begin(), id.end());
    REQUIRE(at != b.end());
    return static_cast<size_t>(at - b.begin());
}

// The verdict on `planned` as the new file of `old`: the header as one new piece, the rest copied.
ag4_status verdict(const Bytes& old, const Bytes& planned, bool all_named = true) {
    const MemorySource src(old);
    const FileModel model = read_asf(src, ReaderOptions());
    const size_t header = static_cast<size_t>(number(old, 16, 8)), behind = old.size() - header;
    WritePlan plan;
    plan.old_size = old.size();
    if (all_named)
        for (const TagInstance& t : model.tags) plan.named_objects.push_back(t.range);
    plan.steps.push_back(emit_step({0, header}, RangeKind::Tag, Bytes(planned.begin(), planned.end() - static_cast<std::ptrdiff_t>(behind))));
    plan.steps.push_back(copy_step({header, behind}, RangeKind::Audio));
    return status_of([&] { verify_asf_header(plan, src, model, Limits()); });
}

Bytes saved(const std::string& name, const std::string& changes) {
    const tagsave::TagFile f(av::vectors().inputs.at(name), "song.wma");
    REQUIRE(av::Calls(f.h).run(changes) == AG4_OK);
    REQUIRE(tagsave::constant_name(tagsave::save(f.h)) == "AG4_OK");
    return f.contents();
}

}  // namespace

TEST_CASE("verify asf: every changed byte outside the tags and the padding is found", "[asf-write][verify]") {
    const auto [name, changes] = GENERATE(table<std::string, std::string>({{"windows", "text|C|Title||x*300"},
                                                                           {"windows", "text|L|A|fr|x"},
                                                                           {"no_extension", "text|L|A||x"},
                                                                           {"unfinished", "text|C|Title||x*50"},
                                                                           {"wrong_count", "text|C|Title||x*50"},
                                                                           {"wrong_inner", "text|C|Title||x*50"},
                                                                           {"in_the_header", "rmtag|M;rmtag|L"},
                                                                           {"room", "text|L|A|nl|x*50"}}));
    INFO(name << " " << changes);
    const Bytes& old = av::vectors().inputs.at(name);
    const Bytes now = saved(name, changes);
    REQUIRE(verdict(old, now) == AG4_OK);
    // which bytes belong to tags or padding: a walk over the header and its extensions
    const size_t end = static_cast<size_t>(number(now, 16, 8));
    std::vector<bool> free(end, false);
    const std::function<void(size_t, size_t)> walk = [&](size_t at, size_t to) {
        while (to - at >= 24) {
            const size_t size = static_cast<size_t>(number(now, at + 16, 8));
            if (size < 24 || size > to - at) return;
            AsfGuid id{};
            std::copy_n(now.begin() + static_cast<std::ptrdiff_t>(at), 16, id.begin());
            if (id == asf_id::kContentDescription || id == asf_id::kExtendedContentDescription || id == asf_id::kMetadata || id == asf_id::kMetadataLibrary || id == asf_id::kPadding)
                std::fill(free.begin() + static_cast<std::ptrdiff_t>(at), free.begin() + static_cast<std::ptrdiff_t>(at + size), true);
            else if (id == asf_id::kHeaderExtension && size >= 46)
                walk(at + 46, at + 46 + std::min(size - 46, static_cast<size_t>(number(now, at + 42, 4))));
            at += size;
        }
    };
    walk(30, end);
    size_t looked = 0, missed = 0;
    for (size_t i = 0; i < end; ++i) {
        if (free[i]) continue;
        Bytes f = now;
        f[i] ^= std::byte{1};
        if (verdict(old, f) == AG4_OK) ++missed;
        ++looked;
    }
    CHECK(looked > 150);
    CHECK(missed == (changes.starts_with("text|L|A|") && name != "no_extension" ? 6u : 0u));   // the letters of the new language, which are content
}

TEST_CASE("verify asf: an attribute object that nobody named must stay", "[asf-write][verify]") {
    const Bytes& old = av::vectors().inputs.at("windows");
    CHECK(verdict(old, old, false) == AG4_OK);
    CHECK(verdict(old, saved("windows", "text|E|Another||x"), false) == AG4_INTERNAL);
    for (const AsfGuid& id : {asf_id::kContentDescription, asf_id::kExtendedContentDescription, asf_id::kMetadata}) {
        Bytes f = old;
        const size_t at = find(f, id);
        f[at + 40] ^= std::byte{1};
        CHECK(verdict(old, f, false) == AG4_INTERNAL);
        CHECK(verdict(old, f, true) == AG4_OK);
        std::copy(asf_id::kPadding.begin(), asf_id::kPadding.end(), f.begin() + static_cast<std::ptrdiff_t>(at));   // gone: room in its place
        CHECK(verdict(old, f, false) == AG4_INTERNAL);
    }
}

TEST_CASE("verify asf: objects that come, go or change their places are found", "[asf-write][verify]") {
    const Bytes& old = av::vectors().inputs.at("windows");
    const Bytes now = saved("windows", "text|C|Title||x*300");
    const size_t stream = find(now, asf_id::kStreamProperties), length = static_cast<size_t>(number(now, stream + 16, 8));
    const auto at = [](Bytes& b, size_t i) { return b.begin() + static_cast<std::ptrdiff_t>(i); };
    const auto resized = [&](Bytes b, int objects, int64_t bytes) {   // the sizes follow, so that only the objects are wrong
        const auto put = [&](size_t where, uint64_t v, size_t n) {
            for (size_t i = 0; i < n; ++i) b[where + i] = static_cast<std::byte>(v >> (8 * i));
        };
        put(16, number(b, 16, 8) + static_cast<uint64_t>(bytes), 8);
        put(24, number(b, 24, 4) + static_cast<uint64_t>(objects), 4);
        put(find(b, asf_id::kFileProperties) + 40, b.size(), 8);
        return b;
    };
    Bytes gone = now;
    gone.erase(at(gone, stream), at(gone, stream + length));
    CHECK(verdict(old, resized(gone, -1, -static_cast<int64_t>(length))) == AG4_INTERNAL);
    Bytes twice = now;
    twice.insert(at(twice, stream), now.begin() + static_cast<std::ptrdiff_t>(stream), now.begin() + static_cast<std::ptrdiff_t>(stream + length));
    CHECK(verdict(old, resized(twice, 1, static_cast<int64_t>(length))) == AG4_INTERNAL);
    Bytes moved = gone;
    moved.insert(at(moved, 30), now.begin() + static_cast<std::ptrdiff_t>(stream), now.begin() + static_cast<std::ptrdiff_t>(stream + length));
    CHECK(verdict(old, moved) == AG4_INTERNAL);
}

TEST_CASE("verify asf: the bytes behind the header must be copied whole", "[asf-write][verify]") {
    const Bytes& old = av::vectors().inputs.at("windows");
    const MemorySource src(old);
    const FileModel model = read_asf(src, ReaderOptions());
    const uint64_t header = number(old, 16, 8), behind = old.size() - header;
    const auto judged = [&](std::vector<Step> steps) {
        WritePlan plan;
        plan.old_size = old.size();
        plan.steps = std::move(steps);
        return status_of([&] { verify_asf_header(plan, src, model, Limits()); });
    };
    CHECK(judged({copy_step({0, old.size()}, RangeKind::Audio)}) == AG4_OK);
    CHECK(judged({copy_step({0, header}, RangeKind::Audio), copy_step({header, behind}, RangeKind::Audio)}) == AG4_OK);
    CHECK(judged({copy_step({0, header}, RangeKind::Audio), copy_step({header, behind - 1}, RangeKind::Audio)}) == AG4_INTERNAL);
    CHECK(judged({copy_step({0, header}, RangeKind::Audio), copy_step({header + 1, behind - 1}, RangeKind::Audio)}) == AG4_INTERNAL);
    CHECK(judged({copy_step({0, header}, RangeKind::Audio), emit_step({header, behind}, RangeKind::Tag, Bytes(static_cast<size_t>(behind)))}) == AG4_INTERNAL);
}
