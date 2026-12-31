// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/ape_audio.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <utility>

namespace ag4 {
namespace {

// `at` is a position inside the span: the callers read exactly the bytes they index
uint64_t le(std::span<const std::byte> b, size_t at, size_t n) noexcept {
    uint64_t v = 0;
    for (size_t i = n; i-- > 0;) v = (v << 8) | static_cast<unsigned>(b[at + i]);
    return v;
}

void problem(std::vector<std::string>* sink, std::string text) {
    if (sink) sink->push_back(std::move(text));
}

std::string at_text(uint64_t offset) { return " (offset " + std::to_string(offset) + ")"; }

constexpr size_t kScanStep = 64 * 1024;   // the magic scan reads the file in pieces of this size

// A part that lies in front of the audio, at `offset` (inside the file) with its stored `length`: what does not end inside the file is cut at its end,
// reported and recorded in h.cut_at (deviation 2, owner 2026-10-17).  Returns the part as it lies in the file.  `what` is the start of the sentence
// ("the seek table of"), `verb` its verb ("runs", "run").
ByteRange part_in_file(ApeHeader& h, uint64_t offset, uint64_t length, uint64_t file_size, const char* what, const char* verb,
                       std::vector<std::string>* problems) {
    const checked<uint64_t> end = checked<uint64_t>(offset) + length;
    if (end.ok() && end.value() <= file_size) return {offset, length};
    problem(problems, std::string(what) + " " + std::to_string(length) + " bytes at offset " + std::to_string(offset) + " " + verb +
                          " past the end of the file: cut at " + std::to_string(file_size));
    if (!h.cut_at) h.cut_at = offset;
    return {offset, file_size - offset};
}

}  // namespace

std::optional<uint64_t> find_ape_magic(const ByteSource& src, uint64_t from, uint64_t max_scan) {
    const uint64_t size = src.size();
    if (size < 6 || from > size - 6) return std::nullopt;
    const uint64_t window_end = max_scan > size - from ? size : from + max_scan;   // checked: from + max_scan may not be representable
    const uint64_t last = std::min(window_end, size - 6);   // the last position that may start the magic and its version
    for (uint64_t pos = from; pos <= last;) {
        const size_t n = static_cast<size_t>(std::min<uint64_t>(kScanStep, last - pos + 1));   // candidates in this piece
        const Chunk c = read_chunk(src, pos, n + 5);
        for (size_t i = 0; i < n && i + 6 <= c.data.size(); ++i) {
            if (std::memcmp(c.data.data() + i, "MAC ", 4) != 0) continue;
            const uint64_t version = le(c.data, i + 4, 2);
            if (version >= kApeMinVersion && version <= kApeMaxVersion) return pos + i;
        }
        pos += n;
    }
    return std::nullopt;
}

uint32_t ape_old_blocks_per_frame(uint16_t version, uint16_t compression_level) noexcept {
    if (version >= 3950) return 73728u * 4u;
    if (version >= 3900 || (version >= 3800 && compression_level >= 4000)) return 73728u;
    return 9216u;
}

uint64_t ApeHeader::total_blocks() const {
    if (total_frames == 0) return 0;
    const checked<uint64_t> blocks = checked<uint64_t>(total_frames - 1u) * blocks_per_frame + final_frame_blocks;
    return blocks.value("Monkey's Audio: block count");
}

ApeHeader parse_ape_header(const ByteSource& src, uint64_t start, std::vector<std::string>* problems) {
    const uint64_t size = src.size();
    ApeHeader h;
    h.start = start;

    // the magic and the version decide the format
    const Chunk lead = read_chunk(src, start, 6);
    if (lead.data.size() >= 4 && std::memcmp(lead.data.data(), "MAC ", 4) != 0)
        throw Failure(AG4_UNSUPPORTED_FORMAT, "Monkey's Audio: the magic \"MAC \" is missing", static_cast<int64_t>(start));
    if (lead.data.size() < 6) throw Failure(AG4_TRUNCATED, "Monkey's Audio: the file ends inside the magic or the version", static_cast<int64_t>(start));
    h.version = static_cast<uint16_t>(le(lead.data, 4, 2));
    if (h.version < kApeMinVersion || h.version > kApeMaxVersion)
        throw Failure(AG4_UNSUPPORTED_FORMAT, "Monkey's Audio: version " + std::to_string(h.version) + " is outside 3800 to 3990", static_cast<int64_t>(start));
    h.new_format = h.version >= kApeNewFormatVersion;

    if (h.new_format) {
        std::array<std::byte, kApeDescriptorFixed> d{};
        read_exact(src, start, d);
        h.descriptor_bytes = static_cast<uint32_t>(le(d, 8, 4));
        h.header_bytes = static_cast<uint32_t>(le(d, 12, 4));
        h.seek_table_bytes = le(d, 16, 4);
        h.header_data_bytes = static_cast<uint32_t>(le(d, 20, 4));
        h.frame_data_bytes = le(d, 24, 4) | (le(d, 28, 4) << 32);
        h.terminating_bytes = static_cast<uint32_t>(le(d, 32, 4));
        std::memcpy(h.md5.data(), d.data() + 36, 16);
        if (h.descriptor_bytes < kApeDescriptorFixed)
            throw Failure(AG4_INVALID_STRUCTURE, "Monkey's Audio: descriptor size " + std::to_string(h.descriptor_bytes) + " is below 52", static_cast<int64_t>(start) + 8);
        if (h.header_bytes < kApeHeaderFixed)
            throw Failure(AG4_INVALID_STRUCTURE, "Monkey's Audio: header size " + std::to_string(h.header_bytes) + " is below 24", static_cast<int64_t>(start) + 12);

        // The descriptor and the header, extra bytes included, must be there (they are skipped, not read, apart from the 24 fixed header bytes).
        const checked<uint64_t> header_at = checked<uint64_t>(start) + h.descriptor_bytes;
        const uint64_t after_header = (header_at + h.header_bytes).value("Monkey's Audio: header end");
        if (after_header > size) throw Failure(AG4_TRUNCATED, "Monkey's Audio: the file ends inside the descriptor or the header", static_cast<int64_t>(size));
        std::array<std::byte, kApeHeaderFixed> hb{};
        read_exact(src, header_at.value(), hb);
        h.compression_level = static_cast<uint16_t>(le(hb, 0, 2));
        h.format_flags = static_cast<uint16_t>(le(hb, 2, 2));
        h.blocks_per_frame = static_cast<uint32_t>(le(hb, 4, 4));
        h.final_frame_blocks = static_cast<uint32_t>(le(hb, 8, 4));
        h.total_frames = static_cast<uint32_t>(le(hb, 12, 4));
        h.bits_per_sample = static_cast<uint16_t>(le(hb, 16, 2));
        h.channels = static_cast<uint16_t>(le(hb, 18, 2));
        h.sample_rate = static_cast<uint32_t>(le(hb, 20, 4));

        h.descriptor = {start, h.descriptor_bytes};
        h.header = {header_at.value(), h.header_bytes};
        // the parts in front of the audio, each cut at the end of the file
        h.seek_table = part_in_file(h, after_header, h.seek_table_bytes, size, "the seek table of", "runs", problems);
        h.seek_entries = h.seek_table.length / 4;
        h.header_data = part_in_file(h, h.seek_table.end(), h.header_data_bytes, size, "the header data of", "run", problems);
        h.first_frame_offset = h.header_data.end();

        // the frames and the terminating data: recorded, not an error here
        const checked<uint64_t> frames_end = checked<uint64_t>(h.first_frame_offset) + h.frame_data_bytes;
        if (frames_end.ok()) {
            h.frames_end = frames_end.value();
            const checked<uint64_t> term_end = frames_end + h.terminating_bytes;
            if (term_end.ok()) h.terminating_end = term_end.value();
        }
        h.frames_past_file = !h.frames_end || *h.frames_end > size;
        h.terminating_past_file = !h.terminating_end || *h.terminating_end > size;
        if (h.frames_past_file) problem(problems, "the frame data run past the end of the file" + at_text(h.first_frame_offset));
        else if (h.terminating_past_file) problem(problems, "the terminating data run past the end of the file" + at_text(*h.frames_end));
        if (h.format_flags != 0)
            problem(problems, "obsolete format flags (" + std::to_string(h.format_flags) + ") are set in a version " + std::to_string(h.version) + " file");
    } else {
        std::array<std::byte, kApeOldHeaderFixed> d{};
        read_exact(src, start, d);
        h.compression_level = static_cast<uint16_t>(le(d, 6, 2));
        h.format_flags = static_cast<uint16_t>(le(d, 8, 2));
        h.channels = static_cast<uint16_t>(le(d, 10, 2));
        h.sample_rate = static_cast<uint32_t>(le(d, 12, 4));
        const uint32_t wav_header_field = static_cast<uint32_t>(le(d, 16, 4));
        h.terminating_bytes = static_cast<uint32_t>(le(d, 20, 4));
        h.total_frames = static_cast<uint32_t>(le(d, 24, 4));
        h.final_frame_blocks = static_cast<uint32_t>(le(d, 28, 4));
        h.blocks_per_frame = ape_old_blocks_per_frame(h.version, h.compression_level);
        if ((h.format_flags & kApeFlag8Bit) != 0) h.bits_per_sample = 8;
        else if ((h.format_flags & kApeFlag24Bit) != 0) h.bits_per_sample = 24;
        else h.bits_per_sample = 16;
        if ((h.format_flags & kApeFlag8Bit) != 0 && (h.format_flags & kApeFlag24Bit) != 0)
            problem(problems, "both the 8-bit and the 24-bit format flag are set; 8 bits are used");

        // the extras: the peak level, then the number of seek elements
        uint64_t pos = start + kApeOldHeaderFixed;
        std::array<std::byte, 4> w{};
        if ((h.format_flags & kApeFlagHasPeakLevel) != 0) {
            read_exact(src, pos, w);
            h.peak_level = static_cast<uint32_t>(le(w, 0, 4));
            pos += 4;
        }
        if ((h.format_flags & kApeFlagHasSeekElements) != 0) {
            read_exact(src, pos, w);
            h.seek_elements = static_cast<uint32_t>(le(w, 0, 4));
            pos += 4;
        }
        h.header_bytes = static_cast<uint32_t>(pos - start);   // 32, 36 or 40
        h.header = {start, h.header_bytes};

        // the WAV header (not stored with CREATE_WAV_HEADER), the seek table, below 3.81 the bit table
        h.header_data_bytes = (h.format_flags & kApeFlagCreateWavHeader) != 0 ? 0u : wav_header_field;
        h.header_data = part_in_file(h, pos, h.header_data_bytes, size, "the header data of", "run", problems);
        h.seek_table_bytes = uint64_t{h.seek_elements ? *h.seek_elements : h.total_frames} * 4u;
        h.seek_table = part_in_file(h, h.header_data.end(), h.seek_table_bytes, size, "the seek table of", "runs", problems);
        h.seek_entries = h.seek_table.length / 4;
        const uint64_t bit_table_bytes = h.version < 3810 ? h.total_frames : 0u;
        h.bit_table = part_in_file(h, h.seek_table.end(), bit_table_bytes, size, "the bit table of", "runs", problems);
        h.first_frame_offset = h.bit_table.end();
    }

    if (h.seek_entries < h.total_frames)
        problem(problems, "the seek table has " + std::to_string(h.seek_entries) + " entries for " + std::to_string(h.total_frames) + " frames");
    if (h.total_frames == 0) problem(problems, "the file has no frames: no audio");
    if (h.channels == 0) problem(problems, "the number of channels is zero");
    if (h.sample_rate == 0) problem(problems, "the sample rate is zero");
    return h;
}

}  // namespace ag4
