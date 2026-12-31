// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/mpeg_scan.hpp"

#include "core/limits.hpp"

#include <algorithm>
#include <limits>
#include <span>

namespace ag4::mpeg {
namespace {

// The walk goes through the whole audio and reads 64 KiB at a time; the search for the first run usually finds it in the first frames and reads
// 16 KiB at a time, so that it stays inside the block of the head that the reader has read already (one read call per analysis less).
constexpr size_t kWalkBlock = 64 * 1024;
constexpr size_t kSearchBlock = 16 * 1024;

// Positional access with a block that is read again when a request lies outside it (about one read per block when going forward).
class Window {
public:
    Window(const ByteSource& src, size_t block) : src_(src), size_(src.size()), block_(block) {}

    uint64_t size() const noexcept { return size_; }

    // n bytes at `pos`, or nullptr if the source has fewer than n bytes from there.  Valid until the next call.
    const std::byte* get(uint64_t pos, size_t n) {
        if (pos > size_ || size_ - pos < n) return nullptr;
        if (pos < chunk_.offset || pos + n > chunk_.end()) {
            chunk_ = read_chunk(src_, pos, std::max(block_, n));
            if (chunk_.data.size() < n) return nullptr;  // the source became shorter than it said
        }
        return chunk_.data.data() + (pos - chunk_.offset);
    }

private:
    const ByteSource& src_;
    uint64_t size_;
    size_t block_;
    Chunk chunk_;
};

std::optional<FrameHeader> header_in(const std::byte* b) noexcept {
    return parse_frame_header(std::span<const std::byte, 4>(b, 4));
}

struct Chain {
    uint32_t frames = 0;
    uint64_t end = 0;
    bool cut = false;
};

// Follows up to `want` frames of the stream of `first` from `pos` (whose header is `first`).  A frame whose body the data cuts counts, and ends the chain.
Chain follow(Window& w, uint64_t pos, const FrameHeader& first, uint32_t want) {
    Chain c;
    FrameHeader h = first;
    for (;;) {
        ++c.frames;
        const uint64_t next = pos + h.length;
        if (next > w.size()) {
            c.cut = true;
            c.end = w.size();
            return c;
        }
        c.end = next;
        if (c.frames >= want) return c;
        const std::byte* b = next + 4 <= w.size() ? w.get(next, 4) : nullptr;
        if (!b) return c;
        const auto h2 = header_in(b);
        if (!h2 || !same_stream(first, *h2)) return c;
        h = *h2;
        pos = next;
    }
}

}  // namespace

std::optional<Run> find_first_run(const ByteSource& src, uint64_t from, uint64_t limit, Budget& budget, uint32_t min_frames) {
    Window w(src, kSearchBlock);
    const uint64_t scan_end = std::min(limit, w.size());
    uint64_t p = from;
    while (p < scan_end) {
        const std::byte* b = w.get(p, 4);
        if (!b) {  // fewer than four bytes are left: no frame can start here
            budget.scanned(scan_end - p);
            break;
        }
        if (static_cast<unsigned>(b[0]) == 0xFF) {
            if (const auto h = header_in(b)) {
                const Chain c = follow(w, p, *h, min_frames);
                if (c.frames >= min_frames) {
                    budget.structure_found();
                    return Run{p, *h, c.frames, c.end, c.cut};
                }
            }
        }
        budget.scanned(1);
        ++p;
    }
    return std::nullopt;
}

std::optional<Run> last_run(const ByteSource& src, const FrameHeader& stream, uint64_t from, uint64_t to, uint32_t min_frames) {
    if (to <= from) return std::nullopt;
    require_within(to - from, 16 * Limits::kMiB, "the window of the search for the last frames");
    const Chunk chunk = read_chunk(src, from, static_cast<size_t>(to - from));
    const std::byte* d = chunk.data.data();
    const size_t n = chunk.data.size();
    std::optional<Run> result;
    size_t i = 0;
    while (i + 4 <= n) {
        if (static_cast<unsigned>(d[i]) != 0xFF || (static_cast<unsigned>(d[i + 1]) & 0xE0) != 0xE0) {
            ++i;
            continue;
        }
        size_t p = i;
        uint32_t count = 0;
        bool open = false;
        std::optional<FrameHeader> first_header;
        for (;;) {
            if (p + 4 > n) {
                open = true;
                break;
            }
            const auto h = header_in(d + p);
            if (!h || !same_stream(stream, *h)) break;
            if (!first_header) first_header = h;
            ++count;
            p += h->length;
            if (p > n) {
                open = true;  // the last frame is cut by the end of the window
                break;
            }
        }
        if (count >= min_frames) {
            result = Run{from + i, *first_header, count, from + std::min(p, n), open};
            if (open) break;
            i = p;
        } else {
            ++i;
        }
    }
    return result;
}

WalkResult walk_frames(const ByteSource& src, const Run& first, uint64_t audio_end, Budget& budget, bool first_is_header_frame, GapRule rule) {
    Window w(src, kWalkBlock);
    const uint64_t limit = std::min(audio_end, w.size());
    const FrameHeader& stream = first.first;
    WalkResult r;
    r.first_frame = first.start;
    r.end = first.start;

    auto header_at = [&](uint64_t at) -> std::optional<FrameHeader> {
        if (at + 4 > limit) return std::nullopt;
        const std::byte* b = w.get(at, 4);
        if (!b) return std::nullopt;
        const auto h = header_in(b);
        if (!h || !same_stream(stream, *h)) return std::nullopt;
        return h;
    };

    constexpr uint64_t kNone = std::numeric_limits<uint64_t>::max();
    uint64_t pos = first.start;
    uint64_t confirmed = kNone;
    uint32_t old_bitrate = 0;
    const uint64_t slot = stream.layer == Layer::I ? 4 : 1;
    uint64_t first_bitrate_kbps = 0;
    uint64_t gap = 0;   // the bytes looked at one by one since the last accepted frame

    while (pos + 4 <= limit) {
        const auto h = header_at(pos);
        bool accepted = false;
        uint64_t advance = 1;
        if (h) {
            const uint64_t length = h->length;
            const uint64_t next = pos + length;
            if (next > limit) {  // the data cuts this frame: it is not part of the audio
                r.cut_bytes = limit - pos;
                break;
            }
            advance = length;
            const bool last = next + 4 > limit;
            uint64_t follow_pos = kNone;
            bool damaged = false;
            if (!last) {
                if (header_at(next)) {
                    follow_pos = next;
                } else {
                    // the header of the next frame is damaged: the frame behind it follows at the length of this frame with or without padding
                    const uint64_t unpadded = length - (h->padding ? slot : 0);
                    for (uint64_t extra = 0; extra <= slot && follow_pos == kNone; extra += slot) {
                        const uint64_t candidate = next + unpadded + extra;
                        if (candidate + 4 <= limit && header_at(candidate)) {
                            follow_pos = candidate;
                            damaged = true;
                        }
                    }
                }
            }
            accepted = last || follow_pos != kNone || pos == confirmed;
            confirmed = follow_pos;
            if (damaged && follow_pos != kNone) advance = follow_pos - pos;   // skip the frame with the damaged header, too
            if (accepted) {
                const uint32_t kbps = h->bitrate / 1000;
                const bool header_frame = first_is_header_frame && r.frames == 0;   // its bit rate says nothing about the audio
                if (header_frame) {
                    first_bitrate_kbps = kbps;
                } else {
                    if (old_bitrate != 0 && kbps != old_bitrate) r.bitrates_differ = true;
                    old_bitrate = kbps;
                }
                ++r.frames;
                r.bitrate_sum += kbps;
                r.end = next;
                gap = 0;
            }
        }
        if (!accepted) {
            if ((rule == GapRule::StopAtLimit && gap >= budget.unstructured.limit()) ||
                (rule != GapRule::SearchAll && budget.scan_bytes.used() >= budget.scan_bytes.limit())) {
                r.stopped = true;
                r.searched = gap;
                r.lost_bytes -= gap;   // bytes behind the end, not in front of it
                break;
            }
            ++r.lost_bytes;
            ++gap;
            budget.scan_bytes.add(1);
            advance = 1;
        }
        pos += advance;
    }
    if (pos < limit && r.cut_bytes == 0 && !r.stopped) r.lost_bytes += limit - pos;   // fewer than four bytes are left: they belong to no frame
    if (first_is_header_frame && r.frames > 0) {
        --r.frames;
        r.bitrate_sum -= first_bitrate_kbps;
    }
    return r;
}

}  // namespace ag4::mpeg
