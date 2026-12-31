// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/verify_ogg.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "digest/hashes.hpp"
#include "formats/ogg_page.hpp"
#include "formats/ogg_reader.hpp"
#include "io/block_cache.hpp"
#include "write/plan_regions.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ag4 {
namespace {

[[noreturn]] void bug(const std::string& what) { throw Failure(AG4_INTERNAL, "the plan of the Ogg file: " + what); }

// What a walk over the pages saw, as two hashes: of the packets of the stream that is written, and of everything else.
class Reading {
public:
    // `pictures_change`: the PICTURE packets of a FLAC stream are left out like the comment, and so are the count in its first packet and the flags of the last block
    Reading(const ByteSource& src, const Limits& limits, bool pictures_change) : src_(src), limits_(limits), budget_(limits), pictures_change_(pictures_change) {}

    // The pages from `pos` on, to the end of the one that reaches `stop`; returns where that is.
    uint64_t run(uint64_t pos, uint64_t stop, uint64_t end) {
        while (pos < stop) {
            const OggPageRead r = read_ogg_page(src_, pos, end);
            if (r.fault == OggPageFault::None) {
                budget_.ogg_pages.add(1);
                take(r.page);
                pos = r.page.end();
                continue;
            }
            const OggPageSearch s = find_ogg_page(src_, pos + 1, end, limits_.max_scan_without_structure);
            budget_.scan_bytes.add(s.scanned);
            exhausted_ = exhausted_ || s.exhausted;
            const uint64_t next = s.found ? s.page.offset : end;
            feed(others_, pos, next);
            pos = next;
        }
        return pos;
    }

    std::vector<std::byte> packets() { return packets_.finish(); }
    std::vector<std::byte> others() { return others_.finish(); }
    bool comment_seen() const { return comment_seen_; }
    bool exhausted() const { return exhausted_; }   // a search for the next page ended at its limit
    uint32_t next_number() const { return next_number_; }
    std::optional<int64_t> comment_granule() const { return comment_granule_; }
    // FLAC: the count the first packet gives, the metadata packets there are, and whether the last one alone has the flag of the last block
    uint32_t count() const { return count_; }
    uint32_t metadata() const { return metadata_; }
    bool flags_right() const { return flagged_ == 1 && last_flag_; }

private:
    void feed(Xxh3_128& h, uint64_t from, uint64_t to) {
        std::array<std::byte, size_t{16} * 1024> block{};
        while (from < to) {
            const std::span<std::byte> part(block.data(), static_cast<size_t>(std::min<uint64_t>(block.size(), to - from)));
            read_exact(src_, from, part);
            h.update(part);
            from += part.size();
        }
    }
    static void note(Xxh3_128& h, char what, uint64_t value) {
        std::array<std::byte, 9> b{};
        b[0] = static_cast<std::byte>(what);
        for (size_t i = 0; i < 8; ++i) b[i + 1] = static_cast<std::byte>(value >> (8 * i) & 0xFF);
        h.update(b);
    }

    void take(const OggPage& p) {
        if (p.bos && !behind_bos_ && !stream_) {
            const OggStreamKind kind = ogg_stream_kind(src_, p);
            if (kind.audio) {
                stream_ = p.serial;
                flac_ = kind.codec == OggCodec::Flac;
                next_number_ = p.sequence;
                note(packets_, 'F', p.sequence);
                stream_page(p);
                return;
            }
        } else if (p.bos && stream_ == p.serial) {
            ended_ = true;   // another stream with the same number
        }
        if (p.bos) note(others_, 'B', behind_bos_ ? 1 : 0);   // all first pages of a link stand in front of its other pages
        else behind_bos_ = true;
        if (stream_ == p.serial && !ended_) stream_page(p);
        else feed(others_, p.offset, p.end());
    }

    // Whether the packet that begins at `at` with the lacing value `first` is the comment (or a picture, when those change).
    bool is_comment(uint64_t at, uint8_t first) {
        in_metadata_ = false;
        if (index_ == 0) return false;
        if (!flac_) return index_ == 1;
        comment_open_ = false;
        std::array<std::byte, 1> type{std::byte{0xFF}};
        if (first != 0) read_exact(src_, at, type);
        const bool flag = (type[0] & std::byte{0x80}) != std::byte{0};
        behind_metadata_ = behind_metadata_ || type[0] == std::byte{0xFF} || (count_ != 0 && index_ > count_) || (count_ == 0 && last_flag_);
        flag_ = flag;
        counts_ = !behind_metadata_;
        in_metadata_ = counts_ && pictures_change_;
        const std::byte kind = type[0] & std::byte{0x7F};
        if (kind == std::byte{4} && !comment_seen_) return comment_open_ = true;
        if (in_metadata_ && kind == std::byte{6}) return true;
        if (in_metadata_) {
            note(packets_, 'M', std::to_integer<uint64_t>(kind));
            skip_ = 1;
        }
        return false;
    }

    void stream_page(const OggPage& p) {
        if (p.sequence != next_number_) {
            note(packets_, 'G', p.sequence - next_number_);
            counts_ = false;   // a page is missing: the packet that goes on here is not whole, and the planner does not take it for a metadata packet
        }
        next_number_ = p.sequence + 1u;
        if (p.bos) note(packets_, 'B', 0);
        bool lost = false;   // the end of a packet whose start is missing
        if (p.continued && !open_) {
            note(packets_, 'C', 0);
            lost = true;
        } else if (!p.continued && open_) {
            note(packets_, 'D', 0);
            open_ = in_comment_ = in_metadata_ = false;
        }
        bool ended = false, last_is_comment = false;
        uint64_t at = p.body_offset();
        for (uint32_t i = 0; i < p.segment_count; ++i) {
            const uint8_t l = p.lacing[i];
            if (!open_ && !lost) {
                open_ = true;
                in_comment_ = is_comment(at, l);
            }
            if (i == 0 && p.bos && flac_ && index_ == 0 && l >= 9) {   // the count
                std::array<std::byte, 2> count{};
                read_exact(src_, at + 7, count);
                count_ = std::to_integer<uint32_t>(count[0]) << 8 | std::to_integer<uint32_t>(count[1]);
                feed(packets_, at, at + 7);
                if (!pictures_change_) note(packets_, 'N', count_);
                feed(packets_, at + 9, at + l);
            } else if (!in_comment_) {
                feed(packets_, at + skip_, at + l);
            }
            skip_ = 0;
            at += l;
            if (l == 255) continue;
            if (!in_comment_) note(packets_, lost ? 'L' : 'E', 0);
            if (!lost) {
                ++index_;
                ended = true;
                last_is_comment = in_comment_ || in_metadata_;
                if (counts_) {   // a metadata packet that is whole
                    ++metadata_;
                    flagged_ += flag_ ? 1u : 0u;
                    last_flag_ = flag_;
                }
                counts_ = false;
                comment_seen_ = comment_seen_ || (flac_ ? comment_open_ : in_comment_);
            }
            open_ = in_comment_ = in_metadata_ = lost = false;
        }
        if (last_is_comment) comment_granule_ = p.granule;
        else if (!in_comment_ && !in_metadata_ && (ended || p.granule != -1)) note(packets_, 'P', static_cast<uint64_t>(p.granule));
        if (p.eos) note(packets_, 'Z', 0);
    }

    const ByteSource& src_;
    const Limits& limits_;
    Budget budget_;
    Xxh3_128 packets_, others_;
    std::optional<uint32_t> stream_;
    bool exhausted_ = false;
    bool flac_ = false, behind_bos_ = false, ended_ = false;
    bool open_ = false, in_comment_ = false, comment_seen_ = false;
    uint32_t next_number_ = 0, index_ = 0;
    const bool pictures_change_;
    bool comment_open_ = false, counts_ = false, flag_ = false, in_metadata_ = false, behind_metadata_ = false, last_flag_ = false;
    uint32_t count_ = 0, metadata_ = 0, flagged_ = 0, skip_ = 0;
    std::optional<int64_t> comment_granule_;   // of its page, when no packet ends behind it there
};

// Whether the planned file shows a page that begins in copied bytes where the old file has none: bytes that are no page there become one, because a page between
// them goes or because the new bytes behind them complete it (a false page header whose checksum fits by chance or on purpose).
bool made_a_page(const WritePlan& plan, const ByteSource& old, const ByteSource& planned, uint64_t begin, uint64_t end, uint64_t old_end, const Limits& limits) {
    Budget budget(limits);
    size_t step = 0;
    uint64_t at = 0;   // where the step stands in the planned file
    for (uint64_t pos = begin; pos < end;) {
        OggPage page;
        if (const OggPageRead r = read_ogg_page(planned, pos, end); r.fault == OggPageFault::None) {
            page = r.page;
        } else {
            const OggPageSearch s = find_ogg_page(planned, pos + 1, end, limits.max_scan_without_structure);
            budget.scan_bytes.add(s.scanned);
            if (!s.found) return false;
            page = s.page;
        }
        budget.ogg_pages.add(1);
        while (step < plan.steps.size() && at + new_length(plan.steps[step]) <= page.offset) at += new_length(plan.steps[step++]);
        if (step == plan.steps.size()) return false;
        const Step& s = plan.steps[step];
        if (s.kind == StepKind::Copy && read_ogg_page(old, s.source.offset + (page.offset - at), old_end).fault != OggPageFault::None) return true;
        pos = page.end();
    }
    return false;
}

}  // namespace

void verify_ogg_pages(const WritePlan& plan, const ByteSource& src, const FileModel& model, const Limits& limits) {
    if (model.audio_ranges.ranges.empty()) bug("the model has no first page");
    const uint64_t begin = model.audio_ranges.ranges.front().offset, end = model.audio_ranges.limit;
    // where the pages stand in the planned file, and the end of the last change in both
    uint64_t at = 0, new_begin = 0, new_end = 0, change = begin, new_change = 0;
    bool inside = false;
    for (const Step& s : plan.steps) {
        if (!inside && s.source.length > 0 && s.source.end() > begin) {
            if (s.source.offset != begin) bug("the first page is not the start of a step");
            inside = true;
            new_begin = new_change = at;
        }
        at += new_length(s);
        if (!inside || s.source.offset >= end) continue;
        new_end = at;
        if (s.kind != StepKind::Copy) {
            change = s.source.end();
            new_change = at;
        }
    }
    if (change > end) bug("a step covers the end of the pages");
    const std::unique_ptr<ByteSource> planned = planned_file(plan, src);
    const BlockCache old_file(src, uint64_t{64} * 1024), new_file(*planned, uint64_t{64} * 1024);
    Reading before(old_file, limits, plan.ogg_pictures_changed), after(new_file, limits, plan.ogg_pictures_changed);
    uint64_t old_stop = before.run(begin, change, end), new_stop = after.run(new_begin, new_change, new_end);
    // No page behind the last change may keep its number; and where bytes that are no page surround a page that goes, the two walks stop at different places.
    if (before.next_number() != after.next_number() || old_stop - change != new_stop - new_change) {
        old_stop = before.run(old_stop, end, end);
        new_stop = after.run(new_stop, new_end, new_end);
        change = end;
        new_change = new_end;
    }
    const bool same_end = old_stop - change == new_stop - new_change, same_others = before.others() == after.others(), same_packets = before.packets() == after.packets();
    if (!(same_end && same_others && same_packets) && after.exhausted())   // in a longer file more bytes that look like a page fit, and each is read to its end
        throw Failure(AG4_LIMIT_EXCEEDED, "the pages of the saved Ogg file would not be found any more: the search through the bytes that are no page would reach its limit");
    if (!(same_end && same_others && same_packets) && made_a_page(plan, old_file, new_file, new_begin, new_end, end, limits))
        throw Failure(AG4_UNSUPPORTED, "the comment of the Ogg stream cannot be written: bytes between its pages that are no page would become a page");
    if (!same_end) bug("the page of the last change ends elsewhere");
    if (!same_others) bug("a page of another stream, or a page that was valid, differs");
    if (!same_packets) bug("the packets, numbers, flags or granule positions of the stream differ");
    if (before.comment_seen() != after.comment_seen()) bug("the comment packet is not whole");
    if (plan.ogg_pictures_changed) {
        if (!after.flags_right()) bug("the flag of the last metadata block does not stand on the last one alone");
        if (before.count() == 0 ? after.count() != 0 : int64_t{after.count()} - after.metadata() != int64_t{before.count()} - before.metadata()) bug("the count of the metadata packets");
    }
    const std::optional<int64_t> granule = after.comment_granule();
    if (granule && *granule != before.comment_granule().value_or(0)) bug("the granule position of the comment differs");
}

}  // namespace ag4
