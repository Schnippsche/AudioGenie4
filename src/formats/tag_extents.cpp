// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/tag_extents.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"

#include <algorithm>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>

namespace ag4 {
namespace {

constexpr uint64_t kWindow = 16 * 1024;           // the head and the tail that are read once
constexpr uint64_t kLyrics3v1MaxText = 5100;      // the limit of the Lyrics3 v1 specification

using Bytes = std::vector<std::byte>;

bool is(std::span<const std::byte> b, size_t at, std::string_view s) {
    if (at + s.size() > b.size()) return false;
    return std::memcmp(b.data() + at, s.data(), s.size()) == 0;
}

uint32_t le32(std::span<const std::byte> b, size_t at) {
    return static_cast<uint32_t>(b[at]) | (static_cast<uint32_t>(b[at + 1]) << 8) | (static_cast<uint32_t>(b[at + 2]) << 16) |
           (static_cast<uint32_t>(b[at + 3]) << 24);
}

// Reads the first and the last kWindow bytes once; everything inside them is served from memory.
class Reader {
public:
    explicit Reader(const ByteSource& src) : src_(src), size_(src.size()) {
        head_ = read_chunk(src, 0, static_cast<size_t>(std::min<uint64_t>(kWindow, size_)));
        tail_start_ = size_ > kWindow ? size_ - kWindow : 0;
        if (tail_start_ > 0) tail_ = read_chunk(src, tail_start_, static_cast<size_t>(kWindow));
    }

    uint64_t size() const noexcept { return size_; }

    // The bytes [offset, offset + n) clipped to the file.
    Bytes at(uint64_t offset, uint64_t n) const {
        if (offset >= size_) return {};
        n = std::min(n, size_ - offset);
        if (offset + n <= head_.end()) return slice(head_, offset, n);
        if (tail_start_ > 0 && offset >= tail_.offset && offset + n <= tail_.end()) return slice(tail_, offset, n);
        return read_chunk(src_, offset, static_cast<size_t>(n)).data;
    }

private:
    static Bytes slice(const Chunk& c, uint64_t offset, uint64_t n) {
        const auto first = c.data.begin() + static_cast<std::ptrdiff_t>(offset - c.offset);
        return Bytes(first, first + static_cast<std::ptrdiff_t>(n));
    }

    const ByteSource& src_;
    uint64_t size_;
    Chunk head_;
    Chunk tail_;
    uint64_t tail_start_ = 0;
};

// The length of an ID3v2 tag whose header is `h`, or nullopt if it is not one.
std::optional<uint64_t> id3v2_length(std::span<const std::byte> h) {
    if (h.size() < 10 || !is(h, 0, "ID3")) return std::nullopt;
    const unsigned major = static_cast<unsigned>(h[3]);
    if (major < 2 || major > 4 || static_cast<unsigned>(h[4]) == 0xFF) return std::nullopt;
    uint64_t size = 0;
    for (size_t i = 6; i < 10; ++i) {
        const unsigned v = static_cast<unsigned>(h[i]);
        if (v >= 0x80) return std::nullopt;  // not a synchsafe size
        size = (size << 7) | v;
    }
    const bool footer = major == 4 && (static_cast<unsigned>(h[5]) & 0x10) != 0;
    return 10 + size + (footer ? 10 : 0);
}

// An item of an APE tag has at least 11 bytes (value size, flags, a key of 2 characters, its NUL): a count that the size cannot hold is no
// tag (AG3: a footer with a huge number of fields is no tag).
bool ape_count_fits(uint32_t tag_size, uint32_t count) {
    return tag_size >= 32 && static_cast<uint64_t>(count) * 11 <= tag_size - 32;
}

// The length of an APE tag at the start (APEv2 with a header), or nullopt.  Bit 30 of the flags: the tag has no footer, and its size field counts the items alone.
std::optional<uint64_t> ape_leading_length(std::span<const std::byte> h) {
    if (h.size() < 32 || !is(h, 0, "APETAGEX")) return std::nullopt;
    const uint32_t version = le32(h, 8);
    const uint32_t flags = le32(h, 20);
    if (version != 2000 || (flags & 0x80000000u) == 0 || (flags & 0x20000000u) == 0) return std::nullopt;  // has a header, and this is it
    const bool fits = (flags & 0x40000000u) != 0 ? static_cast<uint64_t>(le32(h, 16)) * 11 <= le32(h, 12) : ape_count_fits(le32(h, 12), le32(h, 16));
    if (!fits) return std::nullopt;
    return 32 + static_cast<uint64_t>(le32(h, 12));
}

}  // namespace

std::optional<uint64_t> leading_tag_length(std::span<const std::byte> header, TagKind* kind) {
    if (const auto id3 = id3v2_length(header)) {
        if (kind) *kind = TagKind::Id3v2;
        return id3;
    }
    if (const auto ape = ape_leading_length(header)) {
        if (kind) *kind = TagKind::Ape;
        return ape;
    }
    return std::nullopt;
}

namespace {

// The tags one directly behind the other from offset 0 (`head(p)`: the first 32 bytes at p, fewer at the end of the file), appended to
// `leading`; returns the end of the last one.  A tag whose header is valid but whose size does not fit the file ends them with a warning.
template <class Head, class Count>
uint64_t find_leading(uint64_t size, Head&& head, std::vector<TagExtent>& leading, Count&& count_tag, Diagnostics& diagnostics) {
    uint64_t p = 0;
    for (;;) {
        const Bytes h = head(p);
        TagKind kind = TagKind::Id3v2;
        const std::optional<uint64_t> length = leading_tag_length(h, &kind);
        if (!length) break;
        uint64_t end = 0;
        if (!checked_add(p, *length, end) || end > size) {
            diagnostics.add(Severity::Warning, p, kind == TagKind::Id3v2 ? "id3v2" : "ape",
                            std::string(kind == TagKind::Id3v2 ? "ID3v2" : "APE") + " tag of " + std::to_string(*length) + " bytes is larger than the file");
            break;
        }
        count_tag();
        leading.push_back({kind, {p, *length}});
        p = end;
    }
    return p;
}

// The APE tag whose footer ends at `end` (`at` as for find_trailing), or nullopt: the preamble, version 1000 or 2000, not a header, the count
// fits, the size fits in front of `end` and behind `region_begin`, and the header present if the flags say so (the APE specification).
template <class At>
std::optional<TagExtent> ape_by_footer(uint64_t end, uint64_t region_begin, At& at) {
    if (end < 32) return std::nullopt;
    const Bytes f = at(end - 32, 32);
    if (!is(f, 0, "APETAGEX")) return std::nullopt;
    const uint32_t version = le32(f, 8);
    const uint32_t tag_size = le32(f, 12);
    const uint32_t flags = le32(f, 20);
    const bool has_header = (flags & 0x80000000u) != 0;
    const bool is_header = (flags & 0x20000000u) != 0;
    const uint64_t total = static_cast<uint64_t>(tag_size) + (has_header ? 32 : 0);
    if ((version == 1000 || version == 2000) && !is_header && ape_count_fits(tag_size, le32(f, 16)) && total <= end && end - total >= region_begin &&
        (!has_header || is(at(end - total, 8), 0, "APETAGEX")))
        return TagExtent{TagKind::Ape, {end - total, total}};
    return std::nullopt;
}

// The ID3v2.4 tag whose footer ends at `end` (structure document of ID3v2.4, chapters 3.4 and 5: a tag at the end of the file is appended with a footer, a copy
// of the header with "3DI"), or nullopt: the version, the flag and the size of both agree, and the tag lies behind `region_begin`.
template <class At>
std::optional<TagExtent> id3v2_by_footer(uint64_t end, uint64_t region_begin, At& at) {
    if (end < 20) return std::nullopt;
    Bytes f = at(end - 10, 10);
    if (!is(f, 0, "3DI") || f[3] != std::byte{4}) return std::nullopt;
    f[0] = std::byte{'I'};
    f[2] = std::byte{'3'};
    f[1] = std::byte{'D'};
    const std::optional<uint64_t> length = id3v2_length(f);
    if (!length || (static_cast<unsigned>(f[5]) & 0x10) == 0 || *length > end || end - *length < region_begin) return std::nullopt;
    const Bytes h = at(end - *length, 10);
    if (h.size() != 10 || id3v2_length(h) != length || h[3] != f[3] || (static_cast<unsigned>(h[5]) & 0x10) == 0) return std::nullopt;
    return TagExtent{TagKind::Id3v2, {end - *length, *length}};
}

// Whether an APE header at `start` is valid by the same checks: the preamble, version 1000 or 2000, a header (and flagged as having one), the
// count fits, the tag lies behind `region_begin` and inside the `size` bytes of the file, and its footer is there.
template <class At>
bool ape_header_valid(uint64_t start, uint64_t size, uint64_t region_begin, At& at) {
    if (start < region_begin || size - start < 32) return false;
    const Bytes h = at(start, 32);
    if (!is(h, 0, "APETAGEX")) return false;
    const uint32_t version = le32(h, 8);
    const uint32_t tag_size = le32(h, 12);
    const uint32_t flags = le32(h, 20);
    if ((version != 1000 && version != 2000) || (flags & 0x80000000u) == 0 || (flags & 0x20000000u) == 0 || !ape_count_fits(tag_size, le32(h, 16)))
        return false;
    const uint64_t total = 32 + static_cast<uint64_t>(tag_size);
    return total <= size - start && is(at(start + total - 32, 8), 0, "APETAGEX");
}

// Whether the "TAG" at end - 128 lies inside an APE tag and is therefore no ID3v1 tag (the owner's decision of 2026-11-06):
// - a valid APE footer ends the file: the APE specification puts an ID3v1 tag behind the APE tag, so none follows it;
// - the "TAG" is the one of an "APETAGEX" at end - 131 that is a valid APE header or footer (mutagen 1.48.1, find_id3v1: "if TAG is part of
//   APETAGEX assume this is an APEv2 tag", here with the checks of the APE tag).
template <class At>
bool tag_inside_ape(uint64_t end, uint64_t region_begin, At& at) {
    if (ape_by_footer(end, region_begin, at)) return true;
    if (end < 131 || end - 131 < region_begin || !is(at(end - 131, 8), 0, "APETAGEX")) return false;
    const uint64_t p = end - 131;
    return ape_header_valid(p, end, region_begin, at) || ape_by_footer(p + 32, region_begin, at).has_value();
}

// The tags one directly behind the other up to the end of the file (`at(p, n)`: the bytes [p, p + n) clipped to the file), found from the
// end; none starts in front of `region_begin`.  Appended to `trailing` in file order; returns the start of the first one (`size` without).
template <class At, class Count>
uint64_t find_trailing(uint64_t size, uint64_t region_begin, At&& at, std::vector<TagExtent>& trailing, Count&& count_tag) {
    std::vector<TagExtent> backwards;
    uint64_t end = size;
    bool first = true;
    for (;;) {
        std::optional<TagExtent> found;

        // ID3v1: "TAG" in the last 128 bytes (and "TAG+" 227 bytes in front of it), unless that "TAG" lies inside an APE tag
        if (first && end >= 128 && end - 128 >= region_begin && is(at(end - 128, 3), 0, "TAG") && !tag_inside_ape(end, region_begin, at) &&
            !id3v2_by_footer(end, region_begin, at)) {
            uint64_t start = end - 128;
            if (start >= 227 && start - 227 >= region_begin && is(at(start - 227, 4), 0, "TAG+")) start -= 227;
            found = TagExtent{TagKind::Id3v1, {start, end - start}};
        }
        first = false;

        if (!found) found = ape_by_footer(end, region_begin, at);   // an APE footer
        if (!found) found = id3v2_by_footer(end, region_begin, at);

        // Lyrics3 v2: "LYRICSBEGIN", the fields, six digits, "LYRICS200".  The six digits count "LYRICSBEGIN" and the fields, not themselves and
        // not "LYRICS200" (the specification; real files: "000037" for LYRICSBEGIN and 26 bytes of fields).
        if (!found && end >= 26 && end - 26 >= region_begin) {
            const Bytes f = at(end - 15, 15);
            if (is(f, 6, "LYRICS200")) {
                bool digits = true;
                uint64_t n = 0;
                for (size_t i = 0; i < 6; ++i) {
                    const unsigned c = static_cast<unsigned>(f[i]);
                    if (c < '0' || c > '9') digits = false;
                    n = n * 10 + (c - '0');
                }
                const uint64_t total = n + 15;
                if (digits && n >= 11 && total <= end && end - total >= region_begin && is(at(end - total, 11), 0, "LYRICSBEGIN"))
                    found = TagExtent{TagKind::Lyrics3v2, {end - total, total}};
            }
        }

        if (!found && end >= 20 && is(at(end - 9, 9), 0, "LYRICSEND")) {  // Lyrics3 v1
            const uint64_t text_end = end - 9;
            const uint64_t window = kLyrics3v1MaxText + 11;
            uint64_t from = text_end > window ? text_end - window : 0;
            from = std::max(from, region_begin);
            const Bytes w = text_end > from ? at(from, text_end - from) : Bytes{};
            const std::string_view marker = "LYRICSBEGIN";
            std::optional<uint64_t> begin;
            for (size_t i = w.size() >= marker.size() ? w.size() - marker.size() + 1 : 0; i-- > 0;) {
                if (is(w, i, marker)) {
                    begin = from + i;
                    break;
                }
            }
            if (begin) found = TagExtent{TagKind::Lyrics3v1, {*begin, end - *begin}};
        }

        if (!found) break;
        count_tag();
        backwards.push_back(*found);
        end = found->range.offset;
    }
    trailing.assign(backwards.rbegin(), backwards.rend());
    return end;
}

// Counts the tags of a file against limits.max_tags_per_file, starting with `before`.
auto tag_counter(const Limits& limits, uint64_t before = 0) {
    return [&limits, total = before]() mutable {
        if (++total > limits.max_tags_per_file)
            throw Failure(AG4_LIMIT_EXCEEDED, "the file has more than " + std::to_string(limits.max_tags_per_file) + " tags");
    };
}

}  // namespace

TagExtents find_tag_extents(const ByteSource& src, const Limits& limits, Diagnostics& diagnostics) {
    Reader r(src);
    const uint64_t size = r.size();
    TagExtents result;
    auto count_tag = tag_counter(limits);
    auto at = [&](uint64_t offset, uint64_t n) { return r.at(offset, n); };

    // ---- the tags at the start
    result.audio_start = find_leading(size, [&](uint64_t p) { return r.at(p, 32); }, result.leading, count_tag, diagnostics);
    // ---- the tags at the end, found from the end of the file; none reaches in front of the end of the leading ones
    result.audio_end = find_trailing(size, result.audio_start, at, result.trailing, count_tag);
    return result;
}

TagExtents find_leading_tags(const ByteSource& src, const Limits& limits, Diagnostics& diagnostics) {
    const uint64_t size = src.size();
    TagExtents result;
    result.audio_end = size;
    auto count_tag = tag_counter(limits);
    result.audio_start = find_leading(size, [&](uint64_t at) { return read_chunk(src, at, 32).data; }, result.leading, count_tag, diagnostics);
    return result;
}

TagExtents find_trailing_tags(const ByteSource& src, uint64_t region_begin, const Limits& limits, uint64_t tags_before) {
    const uint64_t size = src.size();
    TagExtents result;
    result.audio_start = std::min(region_begin, size);
    result.audio_end = size;
    if (region_begin >= size) return result;
    // the last 16 KB of the region, read once; a tag that reaches further is read where it lies
    const Chunk tail = read_chunk(src, std::max(region_begin, size > kWindow ? size - kWindow : 0), static_cast<size_t>(std::min(kWindow, size - region_begin)));
    auto at = [&](uint64_t offset, uint64_t n) -> Bytes {
        if (offset >= size) return {};
        n = std::min(n, size - offset);
        if (offset >= tail.offset && offset + n <= tail.end()) {
            const auto first = tail.data.begin() + static_cast<std::ptrdiff_t>(offset - tail.offset);
            return Bytes(first, first + static_cast<std::ptrdiff_t>(n));
        }
        return read_chunk(src, offset, static_cast<size_t>(n)).data;
    };
    auto count_tag = tag_counter(limits, tags_before);
    result.audio_end = find_trailing(size, result.audio_start, at, result.trailing, count_tag);
    return result;
}

}  // namespace ag4
