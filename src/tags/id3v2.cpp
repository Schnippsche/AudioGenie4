// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/id3v2.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"

#include <algorithm>
#include <array>
#include <optional>

namespace ag4 {
namespace {

constexpr size_t kHeader = 10;

unsigned u8(std::byte b) { return static_cast<unsigned>(b); }

uint32_t be32(std::span<const std::byte> b, size_t at) {
    return (u8(b[at]) << 24) | (u8(b[at + 1]) << 16) | (u8(b[at + 2]) << 8) | u8(b[at + 3]);
}

std::optional<uint32_t> synchsafe(std::span<const std::byte> b, size_t at) {
    uint32_t v = 0;
    for (size_t i = 0; i < 4; ++i) {
        if (u8(b[at + i]) >= 0x80) return std::nullopt;
        v = (v << 7) | u8(b[at + i]);
    }
    return v;
}

bool id_char(std::byte b) {
    const unsigned c = u8(b);
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

// The bytes of the tag behind its header, in "body" coordinates (0 = the first byte behind the 10-byte header).  For a tag with whole-tag
// unsynchronisation the body is read completely and resynchronised; the positions of the removed zero bytes map body positions back to the
// file.  Otherwise bytes are read from the source when they are needed.
class Body {
public:
    Body(const ByteSource& src, uint64_t file_offset, uint32_t size, Budget& budget)
        : src_(src), file_offset_(file_offset), size_(size), budget_(budget) {}

    // The raw tag and its resynchronised copy are held together while the copy is made; the hold of the copy stays with the body.
    void resynchronise(const Limits& limits) {
        require_within(size_, limits.max_tag_size, "the size of the ID3v2 tag");
        const HeldChunk raw = read_held(src_, file_offset_, size_, "the ID3v2 tag", limits.max_tag_size, budget_);
        MemoryHold copy(budget_.memory, resynchronised_cost(raw.chunk.data));   // before the copy is allocated
        Resynchronised r = ag4::resynchronise(raw.chunk.data);
        decoded_hold_ = std::move(copy);
        decoded_ = std::move(r.bytes);
        removed_after_ = std::move(r.removed_after);
        size_ = static_cast<uint32_t>(decoded_.size());
        unsynchronised_ = true;
    }

    uint32_t size() const noexcept { return size_; }

    // n bytes at body position p (fewer at the end).
    std::vector<std::byte> bytes(uint64_t p, uint64_t n) const {
        if (p >= size_) return {};
        n = std::min<uint64_t>(n, size_ - p);
        if (unsynchronised_) return std::vector<std::byte>(decoded_.begin() + static_cast<std::ptrdiff_t>(p), decoded_.begin() + static_cast<std::ptrdiff_t>(p + n));
        return read_chunk(src_, file_offset_ + p, static_cast<size_t>(n)).data;
    }

    // How many zero bytes were dropped behind the positions of body positions [p, p + n).
    uint64_t removed_count(uint64_t p, uint64_t n) const {
        const auto first = std::lower_bound(removed_after_.begin(), removed_after_.end(), p);
        const auto last = std::lower_bound(removed_after_.begin(), removed_after_.end(), p + n);
        return static_cast<uint64_t>(last - first);
    }

    // The file position of body position p.
    uint64_t file_position(uint64_t p) const { return file_offset_ + unsynchronised_position(removed_after_, p); }

    // The positions behind which a zero was dropped, relative to body position p, for the n bytes from p.
    std::vector<uint64_t> removed_within(uint64_t p, uint64_t n) const {
        std::vector<uint64_t> r;
        for (auto it = std::lower_bound(removed_after_.begin(), removed_after_.end(), p); it != removed_after_.end() && *it < p + n; ++it)
            r.push_back(*it - p);
        return r;
    }

    // The file range of the body range [p, p + n).
    ByteRange file_range(uint64_t p, uint64_t n) const {
        const uint64_t begin = file_position(p);
        const uint64_t end = n == 0 ? begin : file_position(p + n - 1) + 1;
        return {begin, end - begin};
    }

    bool unsynchronised() const noexcept { return unsynchronised_; }

private:
    const ByteSource& src_;
    uint64_t file_offset_;
    uint32_t size_;
    Budget& budget_;
    bool unsynchronised_ = false;
    std::vector<std::byte> decoded_;
    std::vector<uint64_t> removed_after_;
    MemoryHold decoded_hold_;   // decoded_ and removed_after_
};

// A frame header at body position p that is plausible: a valid ID with a size that fits the rest of the tag (text of capital letters looks
// like an ID, but not like a size), or the start of the padding, or the end of the frames.
bool header_or_end_at(const Body& body, uint64_t p, uint64_t end, unsigned major) {
    if (p == end) return true;
    const size_t header = major == 2 ? 6 : 10;
    if (p > end || end - p < header) return p <= end;   // too little left for a header: padding or the end
    const std::vector<std::byte> h = body.bytes(p, header);
    if (h.size() < header) return false;
    if (h[0] == std::byte{0}) return true;   // padding
    const size_t id_length = major == 2 ? 3 : 4;
    for (size_t i = 0; i < id_length; ++i)
        if (!id_char(h[i])) return false;
    const uint64_t room = end - p - header;
    if (major == 2) return ((u8(h[3]) << 16) | (u8(h[4]) << 8) | u8(h[5])) <= room;
    const std::optional<uint32_t> safe = synchsafe(h, 4);
    return (safe && *safe <= room) || be32(h, 4) <= room;
}

}  // namespace

namespace {

uint64_t zero_stuffing(std::span<const std::byte> in) {
    uint64_t n = 0;
    for (size_t i = 0; i + 1 < in.size(); ++i) {
        if (in[i] == std::byte{0xFF} && in[i + 1] == std::byte{0}) {
            ++n;
            ++i;
        }
    }
    return n;
}

}  // namespace

uint64_t resynchronised_cost(std::span<const std::byte> in) { return in.size() + 8 * zero_stuffing(in); }

Resynchronised resynchronise(std::span<const std::byte> in) {
    Resynchronised r;
    r.bytes.reserve(in.size());
    r.removed_after.reserve(static_cast<size_t>(zero_stuffing(in)));   // at most in.size()
    for (size_t i = 0; i < in.size(); ++i) {
        r.bytes.push_back(in[i]);
        if (in[i] == std::byte{0xFF} && i + 1 < in.size() && in[i + 1] == std::byte{0}) {
            r.removed_after.push_back(r.bytes.size() - 1);
            ++i;
        }
    }
    return r;
}

uint64_t unsynchronised_position(const std::vector<uint64_t>& removed_after, uint64_t k) {
    const auto dropped = std::lower_bound(removed_after.begin(), removed_after.end(), k);
    return k + static_cast<uint64_t>(dropped - removed_after.begin());
}

Id3v2Tag parse_id3v2(const ByteSource& src, uint64_t offset, uint64_t length, const Limits& limits, Budget& budget, Diagnostics& diagnostics,
                     uint64_t read_limit) {
    const Chunk head = read_chunk(src, offset, kHeader);
    if (head.data.size() < kHeader || u8(head.data[0]) != 'I' || u8(head.data[1]) != 'D' || u8(head.data[2]) != '3')
        throw Failure(AG4_INVALID_STRUCTURE, "not an ID3v2 tag");
    const std::span<const std::byte> h = head.data;
    const unsigned major = u8(h[3]);
    const unsigned flags = u8(h[5]);
    const std::optional<uint32_t> size = synchsafe(h, 6);
    if (major < 2 || major > 4 || !size) throw Failure(AG4_INVALID_STRUCTURE, "not an ID3v2 tag");

    Id3v2Tag result;
    TagInstance& tag = result.tag;
    tag.type = major == 2 ? TagType::Id3v2_2 : (major == 3 ? TagType::Id3v2_3 : TagType::Id3v2_4);
    tag.position = TagPosition::Start;
    tag.range = {offset, length};
    tag.version_major = static_cast<uint8_t>(major);
    tag.version_minor = static_cast<uint8_t>(u8(h[4]));

    if (major == 2 && (flags & 0x40)) {   // v2.2: the compression flag; no scheme was ever defined for it
        diagnostics.add(Severity::Warning, offset, "id3v2", "an ID3v2.2 tag with the compression flag is not read");
        return result;
    }

    Body body(src, offset + kHeader, *size, budget);
    if (major <= 3 && (flags & 0x80)) {
        body.resynchronise(limits);
        result.whole_tag_unsynchronised = true;
    }
    const uint64_t end = body.size();

    uint64_t p = 0;
    if (major >= 3 && (flags & 0x40)) {   // the extended header
        const std::vector<std::byte> e = body.bytes(0, 4);
        uint64_t skip = 0;
        if (e.size() == 4) {
            if (major == 3) skip = 4 + static_cast<uint64_t>(be32(e, 0));   // v2.3: the size does not count its own 4 bytes
            else if (const auto s = synchsafe(e, 0)) skip = *s;            // v2.4: the size counts the whole extended header
        }
        if (skip < 6 || skip > end) {
            tag.damaged = true;
            diagnostics.add(Severity::Warning, offset + kHeader, "id3v2", "the extended header does not fit the tag");
            return result;
        }
        p = skip;
    }

    const size_t header = major == 2 ? 6 : 10;
    size_t count = 0;
    while (p < end) {
        if (end - p < header) {   // too little left for a frame: padding
            tag.padding_start = body.file_position(p);
            break;
        }
        const std::vector<std::byte> fh = body.bytes(p, header);
        if (fh.size() < header) {   // the source ends inside the tag (tag_extents does not let that happen; a direct caller can)
            tag.damaged = true;
            diagnostics.add(Severity::Warning, body.file_position(p), "id3v2", "the tag ends before the size its header gives");
            break;
        }
        if (fh[0] == std::byte{0}) {   // padding
            tag.padding_start = body.file_position(p);
            break;
        }
        Id3v2Frame f;
        size_t id_length = major == 2 ? 3 : 4;
        bool valid = true;
        for (size_t i = 0; i < 3; ++i) valid = valid && id_char(fh[i]);
        if (major >= 3) {
            if (id_char(fh[3])) id_length = 4;
            else if (fh[3] == std::byte{0}) id_length = 3;   // a v2.2 ID padded with a zero byte (old iTunes in v2.3 tags)
            else valid = false;
        }
        if (!valid) {
            tag.damaged = true;
            tag.invalid_tail = body.file_position(p);
            diagnostics.add(Severity::Warning, body.file_position(p), "id3v2", "a frame header is not valid: the walk over the frames ends here");
            break;
        }
        f.id.assign(reinterpret_cast<const char*>(fh.data()), id_length);
        uint64_t frame_size = 0;
        if (major == 2) {
            frame_size = (u8(fh[3]) << 16) | (u8(fh[4]) << 8) | u8(fh[5]);
        } else if (major == 3) {
            frame_size = be32(fh, 4);
        } else {
            const uint32_t plain = be32(fh, 4);
            const std::optional<uint32_t> safe = synchsafe(fh, 4);
            frame_size = safe ? *safe : plain;
            if (safe && *safe != plain) {   // old iTunes wrote plain numbers: take the size behind which a frame header follows
                const bool safe_fits = p + header + *safe <= end && header_or_end_at(body, p + header + *safe, end, major);
                const bool plain_fits = p + header + plain <= end && header_or_end_at(body, p + header + plain, end, major);
                if (!safe_fits && plain_fits) frame_size = plain;
            }
        }
        if (frame_size > end - p - header) {
            tag.damaged = true;
            diagnostics.add(Severity::Warning, body.file_position(p), "id3v2/" + f.id, "the frame runs past the end of the tag");
            break;
        }
        if (++count > limits.max_items_per_tag)
            throw Failure(AG4_LIMIT_EXCEEDED, "the ID3v2 tag has more than " + std::to_string(limits.max_items_per_tag) + " frames");

        // the additional header fields behind the frame header, in the order of the flags
        uint64_t extra = 0;
        if (major >= 3) {
            f.flags = static_cast<uint16_t>((u8(fh[8]) << 8) | u8(fh[9]));
            const unsigned format = u8(fh[9]);
            const std::vector<std::byte> add = body.bytes(p + header, std::min<uint64_t>(frame_size, 10));
            auto take = [&](size_t n) -> std::optional<uint64_t> {
                if (extra + n > add.size()) return std::nullopt;
                const uint64_t at = extra;
                extra += n;
                return at;
            };
            bool fits = true;
            if (major == 3) {
                if (format & 0x80) {   // compression: the decompressed size
                    if (const auto at = take(4)) f.decompressed_size = be32(add, static_cast<size_t>(*at)); else fits = false;
                    f.transform |= kTransformZlib;
                }
                if (format & 0x40) {   // encryption: the method
                    if (take(1)) f.encrypted = true; else fits = false;
                }
                if (format & 0x20) {   // grouping: the group identifier
                    if (const auto at = take(1)) f.group = static_cast<uint8_t>(u8(add[static_cast<size_t>(*at)])); else fits = false;
                }
            } else {
                if (format & 0x40) {
                    if (const auto at = take(1)) f.group = static_cast<uint8_t>(u8(add[static_cast<size_t>(*at)])); else fits = false;
                }
                if (format & 0x08) f.transform |= kTransformZlib;
                if (format & 0x04) {
                    if (take(1)) f.encrypted = true; else fits = false;
                }
                if (format & 0x02 || (flags & 0x80)) f.transform |= kTransformUnsync;   // the frame flag, or the flag of the whole v2.4 tag
                if (format & 0x01) {   // the data length indicator
                    if (const auto at = take(4)) {
                        const auto dl = synchsafe(add, static_cast<size_t>(*at));
                        f.decompressed_size = dl ? *dl : 0;
                    } else {
                        fits = false;
                    }
                }
            }
            if (!fits) {
                tag.damaged = true;
                diagnostics.add(Severity::Warning, body.file_position(p), "id3v2/" + f.id, "the additional header fields do not fit the frame");
                break;
            }
        }
        const uint64_t data_begin = p + header + extra;
        const uint64_t data_length = frame_size - extra;
        f.raw = body.file_range(p, header + frame_size);
        f.data = body.file_range(data_begin, data_length);
        if (body.unsynchronised()) f.transform |= kTransformUnsync;   // the bytes in the file are unsynchronised
        if (body.unsynchronised() || data_length <= read_limit) {   // a resynchronised tag is in memory anyway
            f.bytes_hold = MemoryHold(budget.memory, data_length + 8 * body.removed_count(data_begin, data_length));   // before the copies
            f.bytes = body.bytes(data_begin, data_length);
            if (f.bytes.size() < data_length) {
                tag.damaged = true;
                diagnostics.add(Severity::Warning, body.file_position(p), "id3v2/" + f.id, "the tag ends inside the frame");
                break;
            }
            f.bytes_read = true;
            if (body.unsynchronised()) f.removed_after = body.removed_within(data_begin, data_length);
        }
        result.frames.push_back(std::move(f));
        p += header + frame_size;
    }
    return result;
}

}  // namespace ag4
