// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/verify_asf.hpp"

#include "abi/guard.hpp"
#include "formats/asf_object.hpp"
#include "write/plan_regions.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ag4 {
namespace {

[[noreturn]] void bug(const std::string& what, uint64_t at) { throw Failure(AG4_INTERNAL, "the check of the ASF header: " + what, static_cast<int64_t>(at)); }

uint64_t number(const ByteSource& src, uint64_t at, size_t n) {
    std::array<std::byte, 8> b{};
    read_exact(src, at, std::span<std::byte>(b.data(), n));
    uint64_t v = 0;
    for (size_t i = n; i-- > 0;) v = (v << 8) | std::to_integer<uint64_t>(b[i]);
    return v;
}

AsfGuid id_at(const ByteSource& src, uint64_t at) {
    AsfGuid g{};
    read_exact(src, at, g);
    return g;
}

bool same_bytes(const ByteSource& a, uint64_t at, const ByteSource& b, uint64_t bt, uint64_t length) {
    std::vector<std::byte> x, y;
    for (uint64_t done = 0; done < length; done += x.size()) {
        x.resize(static_cast<size_t>(std::min<uint64_t>(length - done, 65536)));
        y.resize(x.size());
        read_exact(a, at + done, x);
        read_exact(b, bt + done, y);
        if (x != y) return false;
    }
    return true;
}

struct Object {
    AsfGuid id{};
    uint64_t at = 0, size = 0;
};
struct Run {
    std::vector<Object> kept;   // neither attribute object nor padding
    std::vector<Object> tags;   // the attribute objects
    uint64_t all = 0;           // how many objects
    uint64_t stop = 0, end = 0;
};

Run walk(const ByteSource& src, uint64_t begin, uint64_t end, const Limits& limits) {
    Run r;
    r.end = end;
    uint64_t at = begin;
    while (end - at >= 24) {
        const uint64_t size = number(src, at + 16, 8);
        if (size < 24 || size > end - at) break;
        if (++r.all > limits.max_items_per_tag) throw Failure(AG4_LIMIT_EXCEEDED, "more objects in the ASF header than the limit allows", static_cast<int64_t>(at));
        const AsfGuid id = id_at(src, at);
        if (id == asf_id::kContentDescription || id == asf_id::kExtendedContentDescription || id == asf_id::kMetadata || id == asf_id::kMetadataLibrary)
            r.tags.push_back({id, at, size});
        else if (id != asf_id::kPadding)
            r.kept.push_back({id, at, size});
        at += size;
    }
    r.stop = at;
    return r;
}

class Check {
public:
    Check(const ByteSource& old, const ByteSource& now, const std::vector<ByteRange>& named, const Limits& limits) : old_(old), new_(now), named_(named), limits_(limits) {}

    void header(uint64_t begin, uint64_t now) {
        const uint64_t size = number(old_, begin + 16, 8), new_size = number(new_, now + 16, 8);
        if (new_size < 30 || new_size > new_.size() - now) bug("the header is longer than the file", now);
        if (!same_bytes(old_, begin, new_, now, 16) || !same_bytes(old_, begin + 28, new_, now + 28, 2)) bug("the first bytes of the header changed", now);
        const Run a = walk(old_, begin + 30, begin + size, limits_), b = walk(new_, now + 30, now + new_size, limits_);
        const bool lacks_extension = std::none_of(a.kept.begin(), a.kept.end(), [](const Object& o) { return o.id == asf_id::kHeaderExtension; });
        compare(a, b, lacks_extension);
        const uint64_t count = number(old_, begin + 24, 4), new_count = number(new_, now + 24, 4);
        // a count that was wrong keeps its difference, as far as the field can hold it
        if (count + b.all - a.all != new_count && !(count + b.all < a.all && new_count == 0) && !(count + b.all > a.all + UINT32_MAX && new_count == UINT32_MAX))
            bug("the number of objects does not follow", now + 24);
        if (!old_file_size_) return;
        if (!new_file_size_) bug("the File Properties Object is gone", now);
        const uint64_t file_size = broadcast_ || new_.size() == old_.size() ? number(old_, *old_file_size_, 8) : new_.size();
        if (number(new_, *new_file_size_, 8) != file_size) bug("the File Size does not follow", *new_file_size_);
    }

private:
    // The objects of two runs, one for one.
    void compare(const Run& a, const Run& b, bool may_gain_extension) {
        const size_t gained = may_gain_extension && b.kept.size() == a.kept.size() + 1 && b.kept.back().id == asf_id::kHeaderExtension ? 1 : 0;
        if (b.kept.size() != a.kept.size() + gained) bug("an object came or went that is no tag", b.end);
        for (size_t i = 0; i < a.kept.size(); ++i) object(a.kept[i], b.kept[i]);
        auto next = b.tags.begin();
        for (const Object& x : a.tags) {
            if (std::any_of(named_.begin(), named_.end(), [&](const ByteRange& r) { return r.offset == x.at; })) continue;
            next = std::find_if(next, b.tags.end(), [&](const Object& y) { return y.id == x.id && y.size == x.size && same_bytes(old_, x.at, new_, y.at, x.size); });
            if (next == b.tags.end()) bug("an attribute object that nobody named is not in the new file as it was", x.at);
            ++next;
        }
        if (gained != 0) {
            const Object& o = b.kept.back();
            const uint64_t inside = o.size < 46 ? UINT64_MAX : number(new_, o.at + 42, 4);
            if (inside != o.size - 46 || id_at(new_, o.at + 24) != asf_id::kReserved1 || number(new_, o.at + 40, 2) != 6) bug("the new Header Extension Object is not in order", o.at);
            const Run r = walk(new_, o.at + 46, o.at + o.size, limits_);
            if (!r.kept.empty() || r.all == 0 || r.stop != r.end) bug("the new Header Extension Object holds something else than tags", o.at);
        }
        if (a.end - a.stop != b.end - b.stop || !same_bytes(old_, a.stop, new_, b.stop, a.end - a.stop)) bug("the end of a run of objects is not where its size says", b.stop);
    }

    void object(const Object& x, const Object& y) {
        if (x.id != y.id) bug("the objects have another order", y.at);
        if (x.id == asf_id::kHeaderExtension && x.size >= 46 && y.size >= 46 && !in_extension_) return extension(x, y);
        if (x.id == asf_id::kLanguageList && y.size > x.size && x.size >= 26) return languages(x, y);
        if (x.size != y.size) bug("an object that is no tag has another size", y.at);
        if (x.id == asf_id::kFileProperties && x.size >= 104 && !old_file_size_) {
            old_file_size_ = x.at + 40;
            new_file_size_ = y.at + 40;
            broadcast_ = (number(old_, x.at + 88, 4) & 1) != 0;
            if (!same_bytes(old_, x.at, new_, y.at, 40) || !same_bytes(old_, x.at + 48, new_, y.at + 48, x.size - 48)) bug("the File Properties Object changed", y.at);
            return;
        }
        if (!same_bytes(old_, x.at, new_, y.at, x.size)) bug("an object that is no tag changed", y.at);
    }

    void extension(const Object& x, const Object& y) {
        const uint64_t inside = number(old_, x.at + 42, 4), new_inside = number(new_, y.at + 42, 4);
        if (y.size - x.size != new_inside - inside) bug("the two sizes of a Header Extension Object do not go together", y.at);   // modulo 2^64
        if (!same_bytes(old_, x.at, new_, y.at, 16) || !same_bytes(old_, x.at + 24, new_, y.at + 24, 18)) bug("the first bytes of a Header Extension Object changed", y.at);
        in_extension_ = true;
        const uint64_t held = std::min(inside, x.size - 46), new_held = std::min(new_inside, y.size - 46);
        compare(walk(old_, x.at + 46, x.at + 46 + held, limits_), walk(new_, y.at + 46, y.at + 46 + new_held, limits_), false);
        in_extension_ = false;
        if (x.size - 46 - held != y.size - 46 - new_held || !same_bytes(old_, x.at + 46 + held, new_, y.at + 46 + new_held, x.size - 46 - held))
            bug("the bytes behind the objects of a Header Extension Object changed", y.at);
    }

    void languages(const Object& x, const Object& y) {
        const uint64_t count = number(old_, x.at + 24, 2), new_count = number(new_, y.at + 24, 2);
        uint64_t at = y.at + 26, seen = 0;
        for (; at < y.at + y.size; ++seen) at += 1 + number(new_, at, 1);
        if (new_count <= count || seen != new_count || at != y.at + y.size || !same_bytes(old_, x.at + 26, new_, y.at + 26, x.size - 26)) bug("the Language List Object changed", y.at);
    }

    const ByteSource& old_;
    const ByteSource& new_;
    const std::vector<ByteRange>& named_;
    const Limits& limits_;
    bool in_extension_ = false, broadcast_ = false;
    std::optional<uint64_t> old_file_size_, new_file_size_;
};

}  // namespace

void verify_asf_header(const WritePlan& plan, const ByteSource& src, const FileModel& model, const Limits& limits) {
    uint64_t begin = 0, header_end = 0, end = 0;
    for (const LayoutNode& n : model.layout.children) {
        if (n.name == "Header Object" && header_end == 0) begin = n.range.offset, header_end = n.range.end();
        if (!is_tag_node(n)) end = n.range.end();
    }
    if (header_end == 0) bug("the model has no header", 0);
    uint64_t at = 0;   // in the new file
    std::optional<uint64_t> now;
    uint64_t copied = header_end;
    for (const Step& s : plan.steps) {
        if (!now && s.source.length != 0 && s.source.end() > begin) now = at;
        if (s.source.end() > header_end && s.source.offset < end) {
            if (s.kind != StepKind::Copy || s.source.offset > copied) bug("the bytes behind the header are not copied whole", s.source.offset);
            copied = s.source.end();
        }
        at += new_length(s);
    }
    if (!now || copied < end) bug("the bytes behind the header are not copied whole", copied);
    const std::unique_ptr<ByteSource> file = planned_file(plan, src);
    if (*now > file->size() || file->size() - *now < 30) bug("the file ends in front of its header", *now);
    Check(src, *file, plan.named_objects, limits).header(begin, *now);
}

}  // namespace ag4
