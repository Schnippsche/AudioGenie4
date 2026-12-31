// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The entry functions of the fuzz targets (one per reader and codec, and one over the whole public read path).  The targets in fuzz/ and the
// replay of the regression inputs (tests/test_fuzz_regressions.cpp) call the same functions, so an input that once crashed a target runs
// on every platform of the routine check.  A Failure is an expected outcome of damaged input; anything else (a crash, a sanitizer report,
// another exception) is a finding.

#include "core/budget.hpp"
#include "formats/aac.hpp"
#include "formats/aac_reader.hpp"
#include "formats/aiff_reader.hpp"
#include "formats/ape_audio.hpp"
#include "formats/ape_audio_reader.hpp"
#include "formats/asf_object.hpp"
#include "formats/asf_reader.hpp"
#include "formats/flac_frame.hpp"
#include "formats/flac_reader.hpp"
#include "formats/mp4_box.hpp"
#include "formats/mp4_codec.hpp"
#include "formats/mp4_movie.hpp"
#include "formats/mp4_reader.hpp"
#include "formats/mpeg_reader.hpp"
#include "formats/ogg_page.hpp"
#include "formats/ogg_reader.hpp"
#include "formats/probe.hpp"
#include "formats/riff.hpp"
#include "formats/wav_format.hpp"
#include "formats/wav_reader.hpp"
#include "formats/wavpack.hpp"
#include "formats/wavpack_reader.hpp"
#include "images/image_info.hpp"
#include "config/text.hpp"
#include "config/values.hpp"
#include "io/identity.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/analyze.hpp"
#include "session/call_context.hpp"
#include "session/edit_set.hpp"
#include "session/tag_edits.hpp"
#include "testing/injecting_vfs.hpp"
#include "testing/simfs.hpp"
#include "testing/sweep.hpp"
#include "write/aiff_plan.hpp"
#include "write/aiff_tag_plan.hpp"
#include "write/aac_plan.hpp"
#include "write/musepack_plan.hpp"
#include "write/tta_plan.hpp"
#include "write/asf_layout.hpp"
#include "write/asf_tag_plan.hpp"
#include "write/ogg_tag_plan.hpp"
#include "write/ape_audio_plan.hpp"
#include "write/executor.hpp"
#include "write/flac_plan.hpp"
#include "write/flac_tag_plan.hpp"
#include "write/resolve_rules.hpp"
#include "write/wav_tag_plan.hpp"
#include "write/mp4_tag_plan.hpp"
#include "write/mpeg_plan.hpp"
#include "write/mpeg_tag_plan.hpp"
#include "write/verify_mp4.hpp"
#include "write/wav_plan.hpp"
#include "tags/ape.hpp"
#include "tags/asf_attributes.hpp"
#include "tags/asf_attributes_write.hpp"
#include "tags/check_field.hpp"
#include "tags/flac_picture.hpp"
#include "tags/id3v1.hpp"
#include "tags/id3v2.hpp"
#include "tags/id3v2_frames.hpp"
#include "tags/inflate.hpp"
#include "tags/lyrics3.hpp"
#include "tags/mp4_chapters.hpp"
#include "tags/mp4_meta.hpp"
#include "tags/mp4_udta.hpp"
#include "tags/riff_bwf.hpp"
#include "tags/riff_info.hpp"
#include "tags/vorbis_comment.hpp"
#include "text/encoding.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace ag4fuzz {

using Bytes = std::span<const std::byte>;

inline Bytes bytes_of(const uint8_t* data, size_t size) { return {reinterpret_cast<const std::byte*>(data), size}; }

template <class F>
void expecting_failures(F&& f) {
    try {
        f();
    } catch (const ag4::Failure&) {
    }
}

// probe, the MPEG reader, the exact audio ranges
inline void fuzz_mpeg(Bytes in) {
    expecting_failures([&] {
        const ag4::MemorySource src(in);
        (void)ag4::probe(src, "mp3", ag4::Limits::defaults());
        ag4::ReaderOptions o;
        o.extension_hint = "mp3";
        const ag4::FileModel m = ag4::read_mpeg_audio(src, o);
        (void)ag4::compute_audio_ranges(src, m, ag4::Limits::defaults());
        o.exact_frame_scan = true;
        (void)ag4::read_mpeg_audio(src, o);
    });
}

// an ID3v2 tag at the start of the input: the frame walk and the decoders of every frame
inline void fuzz_id3v2(Bytes in) {
    expecting_failures([&] {
        const ag4::MemorySource src(in);
        ag4::Diagnostics d;
        ag4::Budget budget(ag4::Limits::defaults());
        (void)ag4::parse_id3v2(src, 0, in.size(), ag4::Limits::defaults(), budget, d);
    });
    expecting_failures([&] {
        const ag4::MemorySource src(in);
        ag4::Diagnostics d;
        ag4::Budget budget(ag4::Limits::defaults());
        (void)ag4::read_id3v2(src, 0, in.size(), ag4::TextFallback::Windows1252, ag4::Limits::defaults(), budget, d);
    });
}

// an APE tag at the end (footer) and at the start (header) of the input
inline void fuzz_ape(Bytes in) {
    for (const ag4::TagPosition p : {ag4::TagPosition::End, ag4::TagPosition::Start})
        expecting_failures([&] {
            ag4::Budget budget(ag4::Limits::defaults());
            (void)ag4::read_ape(in, 0, p, ag4::TextFallback::Windows1252, ag4::Limits::defaults(), budget);
        });
}

// an ID3v1 tag (the last 128 bytes) and Lyrics3 v1 and v2
inline void fuzz_id3v1_lyrics3(Bytes in) {
    if (in.size() >= 128) {
        expecting_failures([&] {
            ag4::Budget budget(ag4::Limits::defaults());
            (void)ag4::read_id3v1(in.last(128), 0, ag4::TextFallback::Windows1252, budget);
        });
    }
    for (const bool v2 : {true, false}) {
        expecting_failures([&] {
            ag4::Budget budget(ag4::Limits::defaults());
            (void)ag4::read_lyrics3(in, 0, v2, ag4::TextFallback::Windows1252, budget);
        });
    }
}

// zlib (compressed ID3v2 frames) and the undoing of unsynchronisation
inline void fuzz_inflate(Bytes in) {
    expecting_failures([&] { (void)ag4::inflate_zlib(in, 1 << 20); });
    expecting_failures([&] { (void)ag4::resynchronise(in); });
}

// the head of a picture
inline void fuzz_image_info(Bytes in) {
    expecting_failures([&] { (void)ag4::image_info(in); });
}

// the first byte chooses the encoding and the fallback, the rest is the text
inline void fuzz_text(Bytes in) {
    if (in.empty()) return;
    const auto e = static_cast<ag4::Encoding>(static_cast<uint8_t>(in[0]) % 6);
    const auto f = static_cast<ag4::TextFallback>(1 + (static_cast<uint8_t>(in[0]) >> 4) % 3);
    const Bytes rest = in.subspan(1);
    expecting_failures([&] { (void)ag4::decode_text(rest, e, f); });
    expecting_failures([&] { (void)ag4::split_values(rest, e, 64); });
}

// ---- WAV, AIFF and the codecs of their chunks (M2.6a)

// A violated promise of a reader is a finding: an exception that is no Failure, so that libFuzzer and the regression replay both report it.
inline void require(bool ok, const char* what) {
    if (!ok) throw std::logic_error(what);
}

inline void require_model_consistent(const ag4::FileModel& m, uint64_t size) {
    require(ag4::layout_is_consistent(m.layout, size), "the layout is inconsistent");
    require(ag4::layout_covered_bytes(m.layout) == size, "the layout does not cover every byte");
    require(ag4::tags_consistent(m, size), "the tags are inconsistent");
    require(ag4::ranges_valid(m.audio_ranges, size), "the audio ranges are invalid");
}

inline bool inside(const ag4::ByteRange& inner, const ag4::ByteRange& outer) {
    return inner.offset >= outer.offset && inner.length <= outer.length && inner.offset - outer.offset <= outer.length - inner.length;
}

inline void require_items_inside(const ag4::TagInstance& t) {
    for (const ag4::Item& item : t.items) require(inside(item.raw, t.range), "an item lies outside its tag");
}

// the probe, the WAVE reader (RIFF, RIFX, RF64, BW64), the consistency of the model
inline void fuzz_wav(Bytes in) {
    expecting_failures([&] {
        const ag4::MemorySource src(in);
        (void)ag4::probe(src, "wav", ag4::Limits::defaults());
        const ag4::FileModel m = ag4::read_wav(src, ag4::ReaderOptions{});
        require_model_consistent(m, in.size());
    });
}

// the probe, the AIFF reader (AIFF and AIFF-C), the consistency of the model
inline void fuzz_aiff(Bytes in) {
    expecting_failures([&] {
        const ag4::MemorySource src(in);
        (void)ag4::probe(src, "aiff", ag4::Limits::defaults());
        const ag4::FileModel m = ag4::read_aiff(src, ag4::ReaderOptions{});
        require_model_consistent(m, in.size());
    });
}

// The codecs of the chunks.  Byte 0 chooses the codec (low 3 bits) and, for some, the byte order (bit 4) and the fallback (bits 5 and 6); the
// codecs of the INFO text take the code page from bytes 1 and 2; the rest is the payload.
inline void fuzz_riff_tags(Bytes in) {
    if (in.empty()) return;
    const uint8_t sel = static_cast<uint8_t>(in[0]);
    const Bytes rest = in.subspan(1);
    const ag4::ChunkOrder order = (sel & 0x10) ? ag4::ChunkOrder::Big : ag4::ChunkOrder::Little;
    const auto fallback = static_cast<ag4::TextFallback>(1 + ((sel >> 5) & 3) % 3);
    switch (sel & 7) {
        case 0: {
            ag4::Budget budget(ag4::Limits::defaults());
            const ag4::TagInstance t = ag4::read_bext(rest, 12, budget);
            require(t.range.offset == 12 && t.range.length == rest.size(), "bext: the range is not the payload");
            require_items_inside(t);
            break;
        }
        case 1: {
            ag4::Budget budget(ag4::Limits::defaults());
            const ag4::TagInstance t = ag4::read_cart(rest, 12, budget);
            require(t.range.offset == 12 && t.range.length == rest.size(), "cart: the range is not the payload");
            require_items_inside(t);
            break;
        }
        case 2: {
            ag4::Budget budget(ag4::Limits::defaults());
            const ag4::TagInstance t = ag4::read_disp(rest, 12, budget);
            require(t.range.offset == 12 && t.range.length == rest.size(), "DISP: the range is not the payload");
            require_items_inside(t);
            break;
        }
        case 3: {
            if (rest.size() < 2) break;
            const uint16_t code_page = static_cast<uint16_t>(static_cast<uint8_t>(rest[0]) | (static_cast<uint8_t>(rest[1]) << 8));
            ag4::Diagnostics d;
            const ag4::Encoding enc = (sel & 0x20) ? ag4::info_encoding(std::nullopt, 0, d) : ag4::info_encoding(code_page, 0, d);
            // a LIST chunk around the rest: "LIST", size, "INFO", the subchunks
            std::vector<std::byte> file;
            const auto put = [&](uint64_t v, int n) {
                for (int i = 0; i < n; ++i)
                    file.push_back(static_cast<std::byte>(order == ag4::ChunkOrder::Little ? (v >> (8 * i)) & 0xFF : (v >> (8 * (n - 1 - i))) & 0xFF));
            };
            for (const char c : std::string_view("LIST")) file.push_back(static_cast<std::byte>(c));
            put(4 + rest.size() - 2, 4);
            for (const char c : std::string_view("INFO")) file.push_back(static_cast<std::byte>(c));
            file.insert(file.end(), rest.begin() + 2, rest.end());
            ag4::RiffChunk list;
            list.id = {'L', 'I', 'S', 'T'};
            list.header = {0, 8};
            list.payload = {8, file.size() - 8};
            list.declared = file.size() - 8;
            const ag4::MemorySource src(file);
            expecting_failures([&] {
                ag4::Budget budget(ag4::Limits::defaults());
                const ag4::TagInstance t = ag4::read_riff_info(src, list, order, enc, ag4::Limits::defaults(), budget, d);
                require(t.range.offset == 0 && t.range.length == file.size(), "INFO: the range is not the LIST chunk");
                require_items_inside(t);
            });
            break;
        }
        case 4: {
            const ag4::MemorySource src(rest);
            expecting_failures([&] {
                ag4::Budget budget(ag4::Limits::defaults());
                const ag4::ChunkWalk w = ag4::walk_chunks(src, 0, rest.size(), ag4::ChunkOrder::Big, ag4::ChunkAlphabet::Iff, 65536, budget);
                for (const ag4::RiffChunk& c : w.chunks)
                    require(c.header.offset <= rest.size() && inside(c.payload, {0, rest.size()}), "walk_chunks: a chunk lies outside the input");
                ag4::Diagnostics d;
                const ag4::TagInstance t = ag4::read_aiff_text(src, w.chunks, fallback, ag4::Limits::defaults(), budget, d);
                require_items_inside(t);
            });
            break;
        }
        case 5:
            (void)ag4::parse_wav_format(rest, order);
            break;
        case 6:
            if (rest.size() >= 10) (void)ag4::ext80_sample_rate(rest.first<10>());
            break;
        default: {
            // the walk itself, with both alphabets, over the rest
            const ag4::MemorySource src(rest);
            for (const ag4::ChunkAlphabet a : {ag4::ChunkAlphabet::Riff, ag4::ChunkAlphabet::Iff})
                expecting_failures([&] {
                    ag4::Budget budget(ag4::Limits::defaults());
                    const ag4::ChunkWalk w = ag4::walk_chunks(src, 0, rest.size(), order, a, 65536, budget);
                    for (const ag4::RiffChunk& c : w.chunks) require(inside(c.payload, {0, rest.size()}), "walk_chunks: a payload lies outside the input");
                });
            break;
        }
    }
}

// ---- FLAC (M2.6b)

// the probe, the FLAC reader, the consistency of the model, the exact audio ranges
inline void fuzz_flac(Bytes in) {
    expecting_failures([&] {
        const ag4::MemorySource src(in);
        (void)ag4::probe(src, "flac", ag4::Limits::defaults());
        const ag4::FileModel m = ag4::read_flac(src, ag4::ReaderOptions{});
        require_model_consistent(m, in.size());
        const ag4::AudioRanges r = ag4::compute_flac_audio_ranges(src, m, ag4::Limits::defaults());
        require(ag4::ranges_valid(r, in.size()), "the exact audio ranges are invalid");
        for (const ag4::ByteRange& b : r.ranges) require(inside(b, {0, in.size()}), "an exact audio range lies outside the input");
    });
}

// the Vorbis comment at offset 0 of the input, the channel mask field
inline void fuzz_vorbis_comment(Bytes in) {
    expecting_failures([&] {
        ag4::Diagnostics d;
        ag4::Budget budget(ag4::Limits::defaults());
        const ag4::VorbisCommentRead r = ag4::read_vorbis_comment(in, 0, ag4::TextFallback::Windows1252, ag4::Limits::defaults(), budget, d);
        const ag4::TagInstance& t = r.tag;
        require_items_inside(t);
        for (const ag4::PictureInfo& p : r.pictures) {
            require(p.item_index < t.items.size() && t.items[p.item_index].kind == ag4::ItemKind::Picture, "vorbis: a picture without its item");
            if (!p.linked) require(inside(p.data, t.items[p.item_index].raw), "vorbis: the picture data lie outside its field");
        }
        (void)ag4::vorbis_channel_mask(t);
    });
}

// the PICTURE block
inline void fuzz_flac_picture(Bytes in) {
    expecting_failures([&] {
        ag4::Budget budget(ag4::Limits::defaults());
        const ag4::FlacPictureRead p = ag4::read_flac_picture(in, 0, ag4::Limits::defaults(), budget);
        const ag4::ByteRange all{0, in.size()};
        require(inside(p.item.raw, all), "picture: the item lies outside the block");
        if (p.item.payload) require(inside(*p.item.payload, all), "picture: the data lie outside the block");
        require(inside(p.info.data, all), "picture: the data range lies outside the block");
    });
}

// The frame header and the walk of the subframes.  Bytes 0-9: the values of STREAMINFO (sample rate 32 bit, bits, channels, minimum and maximum
// block size 16 bit, little endian); the rest is the frame.  The header is parsed as it stands; then the CRC-8 is set right at each possible
// header length (so that the subframe walk is reached without the fuzzer having to find the checksum) and the walk is run over what follows.
inline void fuzz_flac_frame(Bytes in) {
    if (in.size() < 10) return;
    const auto u8 = [&](size_t i) { return static_cast<uint32_t>(static_cast<uint8_t>(in[i])); };
    ag4::FlacStreamValues sv;
    sv.sample_rate = u8(0) | (u8(1) << 8) | (u8(2) << 16) | (u8(3) << 24);
    sv.bits = static_cast<uint8_t>(u8(4));
    sv.channels = static_cast<uint8_t>(u8(5));
    sv.min_block = static_cast<uint16_t>(u8(6) | (u8(7) << 8));
    sv.max_block = static_cast<uint16_t>(u8(8) | (u8(9) << 8));
    const Bytes frame = in.subspan(10);
    (void)ag4::parse_flac_frame_header(frame, sv);
    const ag4::MemorySource src(frame);
    for (size_t n = 5; n <= ag4::kFlacMaxHeaderLength && n <= frame.size(); ++n) {
        std::vector<std::byte> fixed(frame.begin(), frame.end());
        fixed[n - 1] = static_cast<std::byte>(ag4::flac_crc8(std::span<const std::byte>(fixed.data(), n - 1)));
        const auto h = ag4::parse_flac_frame_header(fixed, sv);
        if (!h) continue;
        require(h->length <= fixed.size(), "frame header: the length exceeds the bytes");
        if (h->length != n) continue;   // a longer header whose own CRC-8 holds is another candidate
        expecting_failures([&] {
            const ag4::MemorySource fsrc(fixed);
            ag4::Budget budget(ag4::Limits::defaults());
            const auto end = ag4::flac_frame_end(fsrc, 0, *h, fixed.size(), budget);
            if (end) require(*end > h->length && *end <= fixed.size(), "flac_frame_end: the end lies outside the frame");
        });
    }
    expecting_failures([&] {
        ag4::Budget budget(ag4::Limits::defaults());
        const auto h = ag4::parse_flac_frame_header(frame, sv);
        if (!h) return;
        const auto end = ag4::flac_frame_end(src, 0, *h, frame.size(), budget);
        if (end) require(*end > h->length && *end <= frame.size(), "flac_frame_end: the end lies outside the frame");
    });
}

// ---- MP4 (M2.6c)

// the probe, the MP4 reader, the consistency of the model, the exact audio ranges
inline void fuzz_mp4(Bytes in) {
    expecting_failures([&] {
        const ag4::MemorySource src(in);
        (void)ag4::probe(src, "m4a", ag4::Limits::defaults());
        const ag4::FileModel m = ag4::read_mp4(src, ag4::ReaderOptions{});
        require_model_consistent(m, in.size());
        const ag4::AudioRanges r = ag4::compute_mp4_audio_ranges(src, m, ag4::Limits::defaults());
        require(ag4::ranges_valid(r, in.size()), "the exact audio ranges are invalid");
        for (const ag4::ByteRange& b : r.ranges) require(inside(b, {0, in.size()}), "an exact audio range lies outside the input");
    });
}

// ---- ASF (M2.6d)

// the probe, the ASF reader, the consistency of the model (layout covering every byte, tags, the audio range)
inline void fuzz_asf(Bytes in) {
    expecting_failures([&] {
        const ag4::MemorySource src(in);
        (void)ag4::probe(src, "wma", ag4::Limits::defaults());
        const ag4::FileModel m = ag4::read_asf(src, ag4::ReaderOptions{});
        require_model_consistent(m, in.size());
        require(m.audio_ranges.exact, "asf: the audio ranges are always exact");
        for (const ag4::ByteRange& b : m.audio_ranges.ranges) require(inside(b, {0, in.size()}), "asf: an audio range lies outside the input");
    });
}

// ---- Monkey's Audio (M2.6e)

// the probe, the header codec at offset 0, the Monkey's Audio reader, the consistency of the model (layout covering every byte, tags, the audio range)
inline void fuzz_ape_audio(Bytes in) {
    expecting_failures([&] {
        const ag4::MemorySource src(in);
        (void)ag4::probe(src, "ape", ag4::Limits::defaults());
        std::vector<std::string> problems;
        try {
            const ag4::ApeHeader h = ag4::parse_ape_header(src, 0, &problems);
            require(inside(h.header, {0, in.size()}) || h.header.length == 0, "ape audio: the header lies outside the input");
            require(inside(h.seek_table, {0, in.size()}), "ape audio: the seek table lies outside the input");
            require(inside(h.header_data, {0, in.size()}), "ape audio: the header data lie outside the input");
            require(inside(h.bit_table, {0, in.size()}), "ape audio: the bit table lies outside the input");
            require(h.first_frame_offset <= in.size(), "ape audio: the first frame lies behind the input");
            require(!h.cut_at || (*h.cut_at <= h.first_frame_offset && *h.cut_at >= h.header.end()), "ape audio: the cut part lies outside the parts in front of the frames");
            require(h.seek_entries == h.seek_table.length / 4 || h.seek_table.length % 4 != 0, "ape audio: the seek entries differ from the seek table");
        } catch (const ag4::Failure&) {
        }
        const ag4::FileModel m = ag4::read_ape_audio(src, ag4::ReaderOptions{});
        require_model_consistent(m, in.size());
        require(m.audio_ranges.exact, "ape audio: the audio ranges are always exact");
        for (const ag4::ByteRange& b : m.audio_ranges.ranges) require(inside(b, {0, in.size()}), "ape audio: an audio range lies outside the input");
    });
}

// ---- WavPack (M2.6f)

// the probe, the block header codec at offset 0 with the walk over the sub-blocks of the first block and their decoders, the search for a block, the
// correction-file judgment, the WavPack reader, the consistency of the model (layout covering every byte, tags, the audio range)
inline void fuzz_wavpack(Bytes in) {
    expecting_failures([&] {
        const ag4::MemorySource src(in);
        (void)ag4::probe(src, "wv", ag4::Limits::defaults());
        if (in.size() >= ag4::kWavpackHeaderSize) {
            try {
                const ag4::WavpackBlockHeader h = ag4::parse_wavpack_block_header(in.first(ag4::kWavpackHeaderSize));
                require(h.block_length == uint64_t{h.ck_size} + 8, "wavpack: the block length differs from ckSize + 8");
                const Bytes payload = in.subspan(ag4::kWavpackHeaderSize, static_cast<size_t>(std::min<uint64_t>(in.size() - ag4::kWavpackHeaderSize, h.block_length - ag4::kWavpackHeaderSize)));
                (void)ag4::wavpack_correction_payload(payload);
                try {
                    ag4::walk_wavpack_subblocks(payload, [&](const ag4::WavpackSubBlock& s) {
                        require(s.offset <= payload.size() && s.data.size() <= payload.size() - s.offset, "wavpack: a sub-block lies outside the payload");
                        try {
                            switch (s.id) {
                            case ag4::kWavpackIdChannelInfo: (void)ag4::decode_wavpack_channel_info(s.data); break;
                            case ag4::kWavpackIdSampleRate: (void)ag4::decode_wavpack_custom_rate(s.data); break;
                            case ag4::kWavpackIdDsd: (void)ag4::decode_wavpack_dsd_shift(s.data); break;
                            case ag4::kWavpackIdMd5: (void)ag4::decode_wavpack_md5(s.data); break;
                            default: break;
                            }
                        } catch (const ag4::Failure&) {
                        }
                    });
                } catch (const ag4::Failure&) {
                }
            } catch (const ag4::Failure&) {
            }
        }
        const std::optional<uint64_t> at = ag4::find_wavpack_block(src, 0, in.size());
        require(!at || *at + 10 <= in.size(), "wavpack: the block found lies outside the input");
        const ag4::FileModel m = ag4::read_wavpack(src, ag4::ReaderOptions{});
        require_model_consistent(m, in.size());
        require(m.audio_ranges.exact, "wavpack: the audio ranges are always exact");
        for (const ag4::ByteRange& b : m.audio_ranges.ranges) require(inside(b, {0, in.size()}), "wavpack: an audio range lies outside the input");
    });
}

// ---- Ogg (M2.6g)

// the probe, the Ogg reader (head and tail), the consistency of the model, the exact ranges and the walk over every page (the ranges agree), the
// page search and page read, and the bytes of a stream across pages (the transform of long Vorbis comment items and pictures) over the ranges of
// the items of the tags and over a window chosen by the first bytes of the input
inline void fuzz_ogg(Bytes in) {
    expecting_failures([&] {
        const ag4::MemorySource src(in);
        (void)ag4::probe(src, "ogg", ag4::Limits::defaults());
        const ag4::Limits limits = ag4::Limits::defaults();
        if (in.size() >= 8) {
            uint32_t a = 0;
            uint32_t b = 0;
            std::memcpy(&a, in.data(), 4);
            std::memcpy(&b, in.data() + 4, 4);
            const uint64_t off = a % (in.size() + 1);
            const uint64_t end = std::min<uint64_t>(in.size() + 16, off + (b % 70000));
            try {
                (void)ag4::read_ogg_stream_bytes(src, off, end, limits.max_scan_without_structure);
            } catch (const ag4::Failure&) {
            }
            const ag4::OggPageRead pr = ag4::read_ogg_page(src, off, in.size());
            require(pr.fault != ag4::OggPageFault::None || (pr.page.end() <= in.size() && pr.page.page_size == pr.page.header_size + pr.page.body_size),
                    "ogg: a valid page lies outside the input");
            const ag4::OggPageSearch fs = ag4::find_ogg_page(src, off, in.size(), 1 << 16);
            require(!fs.found || (fs.page.offset >= off && fs.page.end() <= in.size()), "ogg: the page found lies outside the region");
            const ag4::OggPageSearch ls = ag4::find_last_ogg_page(src, 0, off, 1 << 16);
            require(!ls.found || ls.page.end() <= off, "ogg: the last page lies behind the end");
        }
        const ag4::FileModel m = ag4::read_ogg(src, ag4::ReaderOptions{});
        require_model_consistent(m, in.size());
        for (const ag4::TagInstance& t : m.tags) {
            for (const ag4::Item& item : t.items) {
                if (item.raw.length == 0 || item.raw.length > (1u << 20)) continue;
                try {
                    (void)ag4::read_ogg_stream_bytes(src, item.raw.offset, item.raw.offset + item.raw.length, limits.max_scan_without_structure);
                } catch (const ag4::Failure&) {
                }
            }
        }
        const ag4::AudioRanges r = ag4::compute_ogg_audio_ranges(src, m, limits);
        require(ag4::ranges_valid(r, in.size()), "ogg: the exact audio ranges are invalid");
        for (const ag4::ByteRange& b : r.ranges) require(inside(b, {0, in.size()}), "ogg: an exact audio range lies outside the input");
        const ag4::OggWalk w = ag4::walk_ogg(src, m, limits);
        require(w.ranges.ranges.size() == r.ranges.size(), "ogg: the walk and the exact ranges differ");
        (void)w.duration_ms();
    });
}

// ---- AAC (M2.6h)

// the probe, the ADTS header at offset 0 and the ADIF header and the PCE of a raw data block at the start of the input (the PCE parser with the header
// length of the frame at the start), the search for the first frame (a window chosen by the first bytes, and the defaults), the walk over the frames
// and the estimate from the first frame found (the regions, the counts and the work are bounded; the regions lie inside the range and do not overlap),
// and the AAC reader in four configurations: the default estimate and the exact walk, each with the default limits and with small limits (a scan of 64
// bytes, a scan budget of 4 KiB, one tag, one picture, 256 KiB of memory), so that every bound is reached. A Failure is expected.
inline void fuzz_aac(Bytes in) {
    expecting_failures([&] {
        const ag4::MemorySource src(in);
        (void)ag4::probe(src, "aac", ag4::Limits::defaults());
        const std::span<const std::byte> all(in.data(), in.size());
        if (const auto h = ag4::parse_adts_header(all)) {
            require(h->frame_length >= h->header_length && h->header_length >= ag4::kAdtsHeaderSize && h->frame_length <= ag4::kAdtsMaxFrameLength, "aac: the frame length of a valid header is out of range");
            require(h->samples == h->raw_data_blocks * ag4::kAacSamplesPerBlock, "aac: the samples of a header differ from its blocks");
            if (in.size() > h->header_length) (void)ag4::parse_adts_raw_block_pce(all.subspan(h->header_length));
        }
        (void)ag4::parse_adts_raw_block_pce(all);
        (void)ag4::parse_adif_header(all.first(std::min(in.size(), ag4::kAdifMaxHeaderSize)));
        if (in.size() >= 8) {
            uint32_t a = 0;
            uint32_t b = 0;
            std::memcpy(&a, in.data(), 4);
            std::memcpy(&b, in.data() + 4, 4);
            const uint64_t begin = a % (in.size() + 1);
            const uint64_t end = std::min<uint64_t>(in.size(), begin + (b % 70000));
            for (const uint64_t max_scan : {uint64_t{64}, uint64_t{1} << 20}) {
                const ag4::AacStart s = ag4::find_first_adts_frame(src, begin, end, max_scan);
                require(s.kind == ag4::AacStartKind::None || (s.offset >= begin && s.offset <= end && s.skipped == s.offset - begin), "aac: the first frame lies outside the region");
            }
        }
        const ag4::Limits limits = ag4::Limits::defaults();
        const ag4::AacStart start = ag4::find_first_adts_frame(src, 0, in.size(), limits.max_scan_without_structure);
        if (start.kind == ag4::AacStartKind::Adts && start.header) {
            const ag4::AdtsFixedHeader fixed = start.header->fixed();
            ag4::AdtsWalkOptions wo = ag4::AdtsWalkOptions::from(limits);
            for (const uint32_t cap : {uint32_t{0}, uint32_t{3}, uint32_t{1000}}) {
                wo.max_regions = cap;
                wo.max_issues = cap;
                wo.max_gap_scan = cap == 3 ? 16 : limits.max_scan_without_structure;
                wo.max_scan_total = cap == 3 ? 256 : limits.max_scan_bytes_per_analysis;
                const ag4::AdtsWalk w = ag4::walk_adts(src, start.offset, in.size(), fixed, wo);
                require(w.regions.size() <= cap && w.issues.size() <= cap, "aac: the walk kept more regions or issues than allowed");
                require(w.samples == w.blocks * ag4::kAacSamplesPerBlock, "aac: the samples of the walk differ from its blocks");
                require(w.frames <= (in.size() - start.offset) / ag4::kAdtsHeaderSize, "aac: the walk counted more frames than the range holds");
                require(w.frame_bytes <= in.size() - start.offset, "aac: the frame bytes of the walk exceed the range");
                uint64_t previous_end = start.offset;
                for (const ag4::AdtsRegion& r : w.regions) {
                    require(r.offset >= previous_end && r.length <= in.size() && r.offset <= in.size() - r.length, "aac: a region of the walk overlaps or lies outside the range");
                    previous_end = r.offset + r.length;
                }
            }
            (void)ag4::estimate_adts_samples(src, start.offset, in.size(), fixed);
        }
        const auto read = [&](bool exact, bool small) {
            ag4::ReaderOptions o;
            o.exact_frame_scan = exact;
            o.extension_hint = "aac";
            if (small) {
                o.limits.max_scan_without_structure = 64;
                o.limits.max_scan_bytes_per_analysis = 4096;
                o.limits.max_tags_per_file = 1;
                o.limits.max_pictures_per_file = 1;
                o.limits.max_memory_per_handle = 256 * 1024;
            }
            const ag4::FileModel m = ag4::read_aac(src, o);
            require_model_consistent(m, in.size());
            require(m.audio_ranges.exact, "aac: the audio range is always exact");
            for (const ag4::ByteRange& r : m.audio_ranges.ranges) require(inside(r, {0, in.size()}), "aac: an audio range lies outside the input");
            for (const ag4::TagInstance& t : m.tags) require_items_inside(t);
        };
        for (const bool small : {false, true}) {
            for (const bool exact : {false, true}) {
                try {
                    read(exact, small);
                } catch (const ag4::Failure&) {
                }
            }
        }
    });
}

// The attribute objects.  Byte 0 chooses the object (low 2 bits: Content Description, Extended Content Description, Metadata, Metadata Library); the
// rest is the payload behind the 24 header bytes, which sit at offset 0 of the pretended file.  The Language List has two entries.
inline void fuzz_asf_attributes(Bytes in) {
    if (in.empty()) return;
    expecting_failures([&] {
        const auto which = static_cast<ag4::AsfAttributeObject>(static_cast<unsigned>(in[0]) & 3u);
        const Bytes payload = in.subspan(1);
        ag4::Diagnostics d;
        ag4::Budget budget(ag4::Limits::defaults());
        const ag4::AsfAttributesRead r = ag4::read_asf_attributes(which, payload, 0, {"en-US", "de-DE"}, ag4::Limits::defaults(), budget, d);
        const ag4::TagInstance& t = r.tag;
        require(t.range.offset == 0 && t.range.length == 24 + payload.size(), "asf attributes: the range of the tag is not the object");
        require_items_inside(t);
        uint64_t end = 0;
        for (const ag4::Item& item : t.items) {
            require(item.raw.offset >= end, "asf attributes: items overlap or are out of order");
            end = item.raw.end();
            if (item.payload) require(inside(*item.payload, item.raw), "asf attributes: the value lies outside its item");
        }
        for (const ag4::PictureInfo& p : r.pictures) {
            require(p.item_index < t.items.size() && t.items[p.item_index].kind == ag4::ItemKind::Picture, "asf attributes: a picture without its item");
            require(inside(p.data, t.items[p.item_index].raw), "asf attributes: the picture data lie outside their attribute");
            require(p.size == p.data.length, "asf attributes: the picture size differs from its data");
        }
    });
}

// The parsers of the header objects.  Byte 0 chooses the parser (File Properties, Stream Properties, Extended Stream Properties, Header Extension,
// Data header, Language List, Header Object, the object walk); the rest is the payload.
inline void fuzz_asf_object(Bytes in) {
    if (in.empty()) return;
    expecting_failures([&] {
        const unsigned which = static_cast<unsigned>(in[0]) % 8u;
        const Bytes p = in.subspan(1);
        std::vector<std::string> problems;
        switch (which) {
            case 0: (void)ag4::parse_asf_file_properties(p, &problems); break;
            case 1: {
                const auto s = ag4::parse_asf_stream_properties(p, &problems);
                if (s && s->audio) require(s->audio->extra_available <= s->audio->extra_size, "asf object: more codec bytes than cbSize");
                break;
            }
            case 2: {
                const auto e = ag4::parse_asf_extended_stream(p, &problems);
                if (e && e->embedded.length > 0) require(inside(e->embedded, {0, p.size()}), "asf object: the embedded object lies outside the payload");
                break;
            }
            case 3: {
                const auto h = ag4::parse_asf_header_extension(p, &problems);
                if (h) require(inside(h->data, {0, p.size()}), "asf object: the extension data lie outside the payload");
                break;
            }
            case 4: (void)ag4::parse_asf_data_header(p, &problems); break;
            case 5: {
                ag4::Budget budget(ag4::Limits::defaults());
                (void)ag4::parse_asf_language_list(p, budget, &problems);
                break;
            }
            case 6: (void)ag4::parse_asf_header(p, &problems); break;
            default: {
                const ag4::MemorySource src(p);
                ag4::Budget budget{ag4::Limits::defaults()};
                const ag4::AsfObjectWalk w = ag4::walk_asf_objects(src, 0, p.size(), 1000, budget);
                uint64_t end = 0;
                for (const ag4::AsfObject& o : w.objects) {
                    require(o.range.offset >= end && o.range.end() <= p.size(), "asf object: an object lies outside the run or overlaps");
                    require(inside(o.payload, o.range), "asf object: the payload lies outside its object");
                    end = o.range.end();
                }
                break;
            }
        }
    });
}

// the invariants every read tag keeps: its items and pictures lie inside it (tags_consistent)
inline void require_tag_read_consistent(const ag4::TagRead& r, uint64_t size) {
    ag4::FileModel m;
    m.tags.push_back(r.tag);
    m.pictures = r.pictures;
    for (ag4::PictureInfo& p : m.pictures) p.tag_index = 0;
    require(ag4::tags_consistent(m, size), "mp4 tag: the tag is inconsistent");
}

inline void mp4_meta_visit(const ag4::ByteSource& src, const std::vector<ag4::Mp4Box>& boxes, uint64_t size, uint64_t duration_ms, uint32_t& budget_left) {
    const ag4::Limits limits = ag4::Limits::defaults();
    const ag4::Mp4Box* keys = ag4::find_box(boxes, ag4::mp4_type("keys"));
    for (const ag4::Mp4Box& b : boxes) {
        if (budget_left == 0) return;
        --budget_left;
        const auto sound = [&](auto&& f) { expecting_failures([&] { f(); }); };
        if (b.type == ag4::mp4_type("ilst")) {
            sound([&] {
                ag4::Diagnostics d;
                ag4::Budget budget(limits);
                require_tag_read_consistent(ag4::read_mp4_ilst(src, b, ag4::TextFallback::Windows1252, limits, budget, d), size);
            });
            for (const ag4::Mp4Box* k : {keys, static_cast<const ag4::Mp4Box*>(nullptr)})
                sound([&] {
                    ag4::Diagnostics d;
                    ag4::Budget budget(limits);
                    require_tag_read_consistent(ag4::read_mp4_mdta(src, k, b, ag4::TextFallback::Windows1252, limits, budget, d), size);
                });
        } else if (b.type == ag4::mp4_type("udta")) {
            sound([&] {
                ag4::Diagnostics d;
                ag4::Budget budget(limits);
                require_tag_read_consistent(ag4::read_qt_udta(src, b, limits, budget, d), size);
            });
            sound([&] {
                ag4::Diagnostics d;
                ag4::Budget budget(limits);
                require_tag_read_consistent(ag4::read_3gpp_assets(src, b, limits, budget, d), size);
            });
        } else if (b.type == ag4::mp4_type("ID32")) {
            for (const ag4::TextFallback f : {ag4::TextFallback::Windows1252, ag4::TextFallback::Utf8Strict})
                sound([&] {
                    ag4::Diagnostics d;
                    ag4::Budget budget(limits);
                    require_tag_read_consistent(ag4::read_id32(src, b, f, limits, budget, d).read, size);
                });
        } else if (b.type == ag4::mp4_type("chpl")) {
            sound([&] {
                ag4::Diagnostics d;
                ag4::Budget budget(limits);
                const ag4::TagInstance t = ag4::read_chpl(src, b, duration_ms, limits, budget, d);
                require_tag_read_consistent(ag4::TagRead{t, {}}, size);
            });
        }
        mp4_meta_visit(src, b.children, size, duration_ms, budget_left);
    }
}

// The chapter text track.  Bytes 0-3 the media timescale, 4-7 the media duration, byte 8 the sample count n (at most 32); then n times
// {offset u16, size u16, duration u16, little endian}; the rest is the file the samples point into.
inline void fuzz_mp4_chapter_track(Bytes in) {
    if (in.size() < 9) return;
    const auto u8 = [&](size_t i) { return static_cast<uint32_t>(static_cast<uint8_t>(in[i])); };
    const uint32_t timescale = u8(0) | (u8(1) << 8) | (u8(2) << 16) | (u8(3) << 24);
    const uint64_t media_duration = u8(4) | (u8(5) << 8) | (u8(6) << 16) | (u8(7) << 24);
    const size_t n = std::min<size_t>(u8(8) % 33, (in.size() - 9) / 6);
    std::vector<ag4::Mp4Sample> samples;
    for (size_t k = 0; k < n; ++k) {
        const size_t at = 9 + 6 * k;
        ag4::Mp4Sample s;
        s.offset = u8(at) | (u8(at + 1) << 8);
        s.size = u8(at + 2) | (u8(at + 3) << 8);
        s.duration = u8(at + 4) | (u8(at + 5) << 8);
        s.chunk = 1;
        s.description = 1;
        samples.push_back(s);
    }
    const Bytes file = in.subspan(9 + 6 * n);
    expecting_failures([&] {
        const ag4::MemorySource src(file);
        const ag4::Limits limits = ag4::Limits::defaults();
        ag4::Budget budget(limits);
        ag4::Diagnostics d;
        const ag4::TagInstance t = ag4::read_chapter_track(src, samples, timescale, media_duration, limits, budget, d);
        require_tag_read_consistent(ag4::TagRead{t, {}}, file.size());
    });
}

// The metadata codecs over walked boxes.  Byte 0: how the rest is wrapped (0 as it stands, 1 inside moov/udta, 2 inside moov/udta/meta behind
// the version and flags, 3 inside moov/udta/meta without them, 4 inside moov/meta behind the version and flags), bytes 1-4 the movie duration in
// ms; the codec of every box of its type, at any depth, runs on it.  With bit 7 of byte 0 set the rest goes to the chapter track codec.
inline void fuzz_mp4_meta(Bytes in) {
    if (in.size() < 5) return;
    const auto u8 = [&](size_t i) { return static_cast<uint32_t>(static_cast<uint8_t>(in[i])); };
    if (u8(0) & 0x80) return fuzz_mp4_chapter_track(in.subspan(1));
    const uint32_t wrap = u8(0) % 5;
    const uint64_t duration_ms = u8(1) | (u8(2) << 8) | (u8(3) << 16) | (u8(4) << 24);
    std::vector<std::byte> file(in.begin() + 5, in.end());
    const auto box = [](const char* type, const std::vector<std::byte>& payload) {
        std::vector<std::byte> b;
        const uint32_t n = static_cast<uint32_t>(payload.size() + 8);
        for (int i = 3; i >= 0; --i) b.push_back(static_cast<std::byte>((n >> (8 * i)) & 0xFF));
        for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::byte>(type[i]));
        b.insert(b.end(), payload.begin(), payload.end());
        return b;
    };
    const std::vector<std::byte> version_flags(4, std::byte{0});
    const auto with_version = [&](std::vector<std::byte> p) {
        p.insert(p.begin(), version_flags.begin(), version_flags.end());
        return p;
    };
    switch (wrap) {
        case 1: file = box("moov", box("udta", file)); break;
        case 2: file = box("moov", box("udta", box("meta", with_version(file)))); break;
        case 3: file = box("moov", box("udta", box("meta", file))); break;
        case 4: file = box("moov", box("meta", with_version(file))); break;
        default: break;
    }
    expecting_failures([&] {
        const ag4::MemorySource src(file);
        const ag4::Limits limits = ag4::Limits::defaults();
        ag4::Budget budget(limits);
        const ag4::Mp4Walk walk = ag4::walk_boxes(src, {0, file.size()}, 0, 0, limits, budget);
        uint32_t budget_left = 4096;
        mp4_meta_visit(src, walk.boxes, file.size(), duration_ms, budget_left);
    });
}

// The codec configurations.  Byte 0 chooses the parser: 0 esds, 1 AudioSpecificConfig, 2 dac3, 3 dec3, 4 dOps, 5 dfLa, 6 alac (bit 7 of byte 0:
// with a channel layout box), 7 the MPEG audio header of the first sample (byte 1: the object type), 8 read_codec_config over a sample entry
// (bytes 1-4 the format 4CC, byte 5 which configuration ranges the entry has, byte 6 whether the first sample is given, whether `chan` is
// present and whether the entry is encrypted); the rest is the payload.
inline void fuzz_mp4_codec(Bytes in) {
    if (in.empty()) return;
    const uint8_t sel = static_cast<uint8_t>(in[0]);
    const Bytes rest = in.subspan(1);
    ag4::Mp4Issues issues;
    expecting_failures([&] {
        switch (sel & 0x7F) {
            case 0: {
                const auto e = ag4::parse_esds(rest, 100, "esds", issues);
                if (e) require(e->decoder_specific_info.size() <= rest.size(), "esds: the decoder specific info exceeds the payload");
                break;
            }
            case 1: {
                const auto c = ag4::parse_audio_specific_config(rest, 100, "asc", issues);
                if (c) (void)c->profile();
                break;
            }
            case 2: (void)ag4::parse_dac3(rest, 100, "dac3", issues); break;
            case 3: {
                const auto e = ag4::parse_dec3(rest, 100, "dec3", issues);
                if (e) require(e->substreams.size() <= e->declared_substreams, "dec3: more substreams than declared");
                break;
            }
            case 4: {
                const auto o = ag4::parse_dops(rest, 100, "dOps", issues);
                if (o) require(o->channel_mapping.size() <= rest.size(), "dOps: the mapping exceeds the payload");
                break;
            }
            case 5: (void)ag4::parse_dfla(rest, 100, "dfLa", issues); break;
            case 6: {
                std::optional<ag4::Mp4ChannelLayout> chan;
                if (sel & 0x80) chan = ag4::Mp4ChannelLayout{0x650002, 0, 0};
                (void)ag4::parse_alac(rest, chan, 100, "alac", issues);
                break;
            }
            case 7: {
                if (rest.empty()) break;
                (void)ag4::parse_mpeg_audio_sample(rest.subspan(1), static_cast<uint8_t>(rest[0]), 100, "sample", issues);
                break;
            }
            case 8: {
                if (rest.size() < 6) break;
                const auto u8 = [&](size_t i) { return static_cast<uint32_t>(static_cast<uint8_t>(rest[i])); };
                const Bytes payload = rest.subspan(6);
                const ag4::MemorySource src(payload);
                ag4::Mp4SampleEntry e;
                e.format = (u8(0) << 24) | (u8(1) << 16) | (u8(2) << 8) | u8(3);
                e.audio = true;
                e.range = {0, payload.size()};
                e.channels = 2;
                e.sample_size = 16;
                e.sample_rate = 44100;
                e.sample_rate_16_16 = 44100u << 16;
                const ag4::ByteRange all{0, payload.size()};
                const uint32_t has = u8(4);
                if (has & 1) e.esds = all;
                if (has & 2) e.dac3 = all;
                if (has & 4) e.dec3 = all;
                if (has & 8) e.dops = all;
                if (has & 16) e.dfla = all;
                if (has & 32) e.alac = all;
                if (has & 64) e.wave_format = e.format;
                if (has & 128) e.sinf_format = ag4::mp4_type("mp4a");
                const uint32_t more = u8(5);
                if (more & 1) e.chan = ag4::Mp4ChannelLayout{0x650002, 0, 0};
                if (more & 2) e.layout = ag4::Mp4EntryLayout::QuickTimeV1;
                if (more & 4) e.layout = ag4::Mp4EntryLayout::QuickTimeV2;
                const std::optional<ag4::ByteRange> first = (more & 8) ? std::optional<ag4::ByteRange>(all) : std::nullopt;
                const ag4::Mp4CodecInfo info = ag4::read_codec_config(src, e, "entry", issues, first);
                (void)ag4::mp4_codec_for_format(e.format, e.format_flags);
                (void)info;
                break;
            }
            default: break;
        }
    });
}

// ---- the whole public read path over custom I/O

struct Stream {
    Bytes data;
};

inline ag4_status AG4_CALL stream_size(void* user, int64_t* out) {
    *out = static_cast<int64_t>(static_cast<Stream*>(user)->data.size());
    return AG4_OK;
}

inline int32_t AG4_CALL stream_read(void* user, int64_t offset, uint8_t* buf, int32_t length) {
    const Bytes d = static_cast<Stream*>(user)->data;
    if (offset < 0 || static_cast<uint64_t>(offset) >= d.size()) return 0;
    const size_t n = std::min<size_t>(static_cast<size_t>(length), d.size() - static_cast<size_t>(offset));
    std::memcpy(buf, d.data() + offset, n);
    return static_cast<int32_t>(n);
}

// A string through the size-query protocol: the call with a small buffer, then with the size it asked for.
template <class Call>
void string_of(Call call) {
    char small[8];
    int32_t needed = 0;
    if (call(small, static_cast<int32_t>(sizeof small), &needed) == AG4_BUFFER_TOO_SMALL && needed > 0 && needed <= (64 << 20)) {
        std::vector<char> buf(static_cast<size_t>(needed));
        (void)call(buf.data(), needed, &needed);
    }
}

inline void walk_items(const ag4_file* f, const int64_t* ids, int32_t count, int depth) {
    for (int32_t i = 0; i < count; ++i) {
        const int64_t id = ids[i];
        ag4_item_info info{};
        info.struct_size = sizeof info;
        if (ag4_get_item_info(f, id, &info, nullptr) != AG4_OK) continue;
        for (int32_t which = AG4_ITEM_KEY; which <= AG4_ITEM_MIME; ++which)
            string_of([&](char* b, int32_t s, int32_t* n) { return ag4_get_item_string(f, id, which, b, s, n, nullptr); });
        for (int32_t k = 0; k < std::min(info.text_count, 16); ++k)
            string_of([&](char* b, int32_t s, int32_t* n) { return ag4_get_item_text(f, id, k, b, s, n, nullptr); });
        for (int32_t k = 0; k < std::min(info.number_count, 16); ++k) {
            int64_t v = 0;
            (void)ag4_get_item_number(f, id, k, &v, nullptr);
        }
        uint8_t small[16];
        int32_t needed = 0;
        int32_t value_type = 0;
        if (ag4_read_item_value(f, id, nullptr, small, sizeof small, &needed, &value_type, nullptr) == AG4_BUFFER_TOO_SMALL && needed > 0 && needed <= (64 << 20)) {
            std::vector<uint8_t> buf(static_cast<size_t>(needed));
            (void)ag4_read_item_value(f, id, nullptr, buf.data(), needed, &needed, &value_type, nullptr);
        }
        if (info.child_count > 0 && depth < 8) {
            int64_t children[64];
            int32_t n = 0;
            if (ag4_list_child_items(f, id, children, 64, &n, nullptr) == AG4_OK) walk_items(f, children, std::min(n, 64), depth + 1);
        }
    }
}

inline void fuzz_open(Bytes in) {
    Stream s{in};
    ag4_io io{};
    io.struct_size = sizeof io;
    io.user = &s;
    io.size = &stream_size;
    io.read_at = &stream_read;
    io.extension_hint = "mp3";
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.io = &io;
    ag4_file* f = nullptr;
    if (ag4_open(nullptr, &o, &f, nullptr) != AG4_OK) return;

    ag4_identity id{};
    id.struct_size = sizeof id;
    (void)ag4_get_identity(f, &id, nullptr);
    ag4_audio_properties p{};
    p.struct_size = sizeof p;
    (void)ag4_get_audio_properties(f, &p, nullptr);
    string_of([&](char* b, int32_t sz, int32_t* n) { return ag4_get_diagnostics(f, b, sz, n, nullptr); });
    int64_t pairs[64];
    int32_t count = 0;
    (void)ag4_get_audio_ranges(f, nullptr, pairs, 32, &count, nullptr);
    for (int32_t field = AG4_FIELD_TITLE; field <= AG4_FIELD_REPLAYGAIN_ALBUM; ++field) {
        string_of([&](char* b, int32_t sz, int32_t* n) { return ag4_get_field(f, field, b, sz, n, nullptr); });
        int32_t values = 0;
        if (ag4_get_field_count(f, field, &values, nullptr) == AG4_OK)
            for (int32_t k = 0; k < std::min(values, 16); ++k)
                string_of([&](char* b, int32_t sz, int32_t* n) { return ag4_get_field_value(f, field, k, b, sz, n, nullptr); });
    }
    int64_t tags[64];
    if (ag4_list_tags(f, tags, 64, &count, nullptr) == AG4_OK) {
        for (int32_t t = 0; t < std::min(count, 64); ++t) {
            ag4_tag_info ti{};
            ti.struct_size = sizeof ti;
            (void)ag4_get_tag_info(f, tags[t], &ti, nullptr);
            int64_t items[256];
            int32_t n = 0;
            if (ag4_list_items(f, tags[t], items, 256, &n, nullptr) == AG4_OK) walk_items(f, items, std::min(n, 256), 0);
        }
    }
    int64_t pictures[64];
    if (ag4_list_pictures(f, pictures, 64, &count, nullptr) == AG4_OK) {
        for (int32_t k = 0; k < std::min(count, 64); ++k) {
            ag4_picture_info pi{};
            pi.struct_size = sizeof pi;
            (void)ag4_get_picture_info(f, pictures[k], &pi, nullptr);
            for (int32_t which = AG4_PICTURE_TEXT_MIME; which <= AG4_PICTURE_TEXT_LINK; ++which)
                string_of([&](char* b, int32_t sz, int32_t* n) { return ag4_get_picture_string(f, pictures[k], which, b, sz, n, nullptr); });
            uint8_t small[16];
            int32_t needed = 0;
            if (ag4_read_picture(f, pictures[k], nullptr, small, sizeof small, &needed, nullptr) == AG4_BUFFER_TOO_SMALL && needed > 0 &&
                needed <= (64 << 20)) {
                std::vector<uint8_t> buf(static_cast<size_t>(needed));
                (void)ag4_read_picture(f, pictures[k], nullptr, buf.data(), needed, &needed, nullptr);
            }
        }
    }
    uint8_t digest[32];
    for (const int32_t a : {AG4_DIGEST_MD5, AG4_DIGEST_SHA256, AG4_DIGEST_XXHASH3_128})
        (void)ag4_audio_digest(f, a, nullptr, digest, sizeof digest, nullptr, nullptr);
    (void)ag4_close(f);
}

// ---- the write path (M3): planner, verifier and executor on SimFs with one injected fault

// The audio of a file as a demuxer sees it: the bytes of its exact audio ranges, one after the other.
inline std::vector<std::byte> audio_bytes_of(std::span<const std::byte> file, const char* extension = "mp3") {
    const ag4::MemorySource src(file);
    const ag4::ConfigValues config;
    const ag4::FileModel model = ag4::read_model(src, extension, config, false);
    const ag4::AudioRanges exact = ag4::compute_exact_audio_ranges(src, model, config.limits());
    std::vector<std::byte> out;
    for (const ag4::ByteRange& r : exact.ranges) out.insert(out.end(), file.begin() + static_cast<std::ptrdiff_t>(r.offset), file.begin() + static_cast<std::ptrdiff_t>(r.offset + r.length));
    return out;
}

// What a save leaves at every verification level, compared byte by byte without the reader: the plan applied to the original, and in it every byte of
// `audio` (the exact ranges of the original; those of an MP4 file stand in sample order) copied, in file order.
inline void require_saved_as_planned(std::span<const std::byte> original, std::span<const std::byte> saved, const ag4::WritePlan& plan, std::vector<ag4::ByteRange> audio) {
    std::stable_sort(audio.begin(), audio.end(), [](const ag4::ByteRange& a, const ag4::ByteRange& b) { return a.offset < b.offset; });
    ag4::WritePlan storage;
    const ag4::WritePlan& patched = ag4::with_patches_applied(plan, storage);
    const auto part = [&](uint64_t offset, uint64_t length) { return original.subspan(static_cast<size_t>(offset), static_cast<size_t>(length)); };
    std::vector<std::byte> expected, copied_audio, wanted_audio;
    for (const ag4::Step& s : patched.steps) {
        if (s.kind == ag4::StepKind::Emit) expected.insert(expected.end(), s.bytes.begin(), s.bytes.end());
        if (s.kind != ag4::StepKind::Copy) continue;
        const auto whole = part(s.source.offset, s.source.length);
        expected.insert(expected.end(), whole.begin(), whole.end());
        for (const ag4::ByteRange& a : audio) {
            const uint64_t from = std::max(a.offset, s.source.offset);
            const uint64_t to = std::min(a.end(), s.source.end());
            if (from >= to) continue;
            const auto kept = part(from, to - from);
            copied_audio.insert(copied_audio.end(), kept.begin(), kept.end());
        }
    }
    for (const ag4::ByteRange& a : audio) {
        const auto bytes = part(a.offset, a.length);
        wanted_audio.insert(wanted_audio.end(), bytes.begin(), bytes.end());
    }
    require(saved.size() == expected.size() && std::equal(saved.begin(), saved.end(), expected.begin()), "the saved file is not the plan applied to the original");
    require(copied_audio == wanted_audio, "the plan does not copy every audio byte of the original");
}

// The changes per tag for an MP3 input (bits 2-3 of byte 5 clear, writing per tag, task 6), built from the control bytes: byte 0 chooses what is
// done (bit 0: set Title in the tag, bit 1: set an item the tag type takes (TXXX in ID3v2, "AG4Test" in APE), bit 2: remove its first item,
// bit 3: add ID3v1, bit 4: add ID3v2.3, bit 5: add ID3v2.4, bit 6: remove the tag, bit 7: add an APE v2 tag, unless the file holds APE v1 or v2), byte 1 chooses the tag: index c(1) % number of tags.  An input without a tag gets only the additions.
// For a FLAC model (writing per tag in FLAC files): the item that bit 1 sets is "AG4TEST" in a Vorbis comment, without a description; bit 2 removes the
// first field of a comment (not its vendor string, which the API does not remove) and no item of the picture run; the changes of bits 0 and 1 are not made to
// the picture run either, as the API refuses them (P10); the additions of bits 3, 4, 5 and 7 become one: a new Vorbis comment when the model has none (P10,
// the rule of the API: no other tag type is created in a FLAC file).
// For a WAV model (writing per tag in WAV files, step 4b): the item that bit 1 sets is "AG4T" in a RIFF INFO list, without a description; bext, cart and DISP
// take no change of a field or item, as the API refuses them (P11) and only bit 6 removes them; the additions of bits 3, 4, 5 and 7 become one: a new INFO
// list when the model has none, else a new `id3 ` chunk (type Id3v2_3) when it has no ID3v2 tag in a chunk (P10; an ID3v2 tag in front of the form does not
// count, the API creates the chunk beside it).
// For an AIFF model (writing per tag in AIFF and AIFF-C files, step 4c): the item that bit 1 sets in a run of text chunks is "ANNO", without a description
// (an ID3v2 tag in an `ID3 ` chunk takes TXXX as in WAV files); the additions of bits 3, 4, 5 and 7 become one: a new run of text chunks when the model has
// no AiffText tag, else a new `ID3 ` chunk (type Id3v2_3) when it has no ID3v2 tag in a chunk (the API refuses a second one of either, and a front ID3v2
// tag does not count).  Nothing here names a once-per-form chunk of another run or a tag the API refuses, so a Failure with the status AG4_INTERNAL
// of plan_aiff_tags is a finding (fuzz_write requires that none occurs on this route).
// The pictures (step 5, plan 2026-11-13-tag-level-pictures.md, Task 5 Step 3) come from byte 2 (bits 3 to 5 are not read here: fuzz_write gives them to the FLAC routes of step 6; the one regression input of the per-tag
// route with bits of byte 2 above bit 2 set, tag_plus_in_a_frame_new_id3v1_structure.bin, has 0x38 and keeps its changes): bit 6 adds the fixed PNG of
// fuzz_png() to the chosen tag where P5 allows it (an ID3v2 tag of an MPEG audio file, an APE v2 tag at its end, the ID3v2 tag of an id3/ID3 chunk, a run of
// PICTURE blocks), and to every new tag of this set that takes one; in a FLAC file without a run it makes a new run with that picture (P13).  It names no
// damaged tag (rule 9) and no place a live item holds (P8: an APIC with the description "fuzz", an APE item "Cover Art (Front)" in any case).  Bit 7 removes
// the first picture item of the chosen tag (a PICTURE block of a run, an APIC, a cover item, a Vorbis picture field) unless it is removed already; and bit 2
// of byte 0 now also removes the first PICTURE block of a run (P1: the API allows ag4_remove_item on it).  So the API can make every set built here.
// Every change goes in through TagEdits::append, as the C API's do, so each carries its sequence number (step 6, P1): the resolver places the general fields
// among them by those numbers.  The set starts from `e`, which may hold field calls already (the mixed FLAC route of fuzz_write).
inline const std::vector<std::byte>& fuzz_png() {
    // a PNG of 1 x 1 pixels, RGBA with 8 bits per sample (32 bits per pixel): the signature, IHDR, IDAT and IEND, 67 bytes, CRCs checked with zlib
    static const std::vector<std::byte> png = [] {
        static const uint8_t b[] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
                                    0x08, 0x06, 0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00, 0x00, 0x00, 0x0A, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0x00, 0x01, 0x00, 0x00,
                                    0x05, 0x00, 0x01, 0x0D, 0x0A, 0x2D, 0xB4, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
        std::vector<std::byte> out;
        for (const uint8_t v : b) out.push_back(static_cast<std::byte>(v));
        return out;
    }();
    return png;
}

// The change ag4_add_picture makes of fuzz_png() with the description "fuzz", the front cover type and the key of the tag.
inline ag4::ItemChange fuzz_picture(uint64_t target, const char* key) {
    ag4::ItemChange c;
    c.op = ag4::ItemOp::AddPicture;
    c.target = target;
    c.key = key;
    const bool thumbnail = c.key == "thmb";
    if (c.key != "covr" && c.key != "com.apple.quicktime.artwork" && !thumbnail) c.description = "fuzz";   // the pictures inside the boxes of an MP4 file have no description
    if (thumbnail) {   // step 8b: a JPEG of the type Other alone
        for (const int v : {0xFF, 0xD8, 0xFF, 0xD9}) c.bytes.push_back(static_cast<std::byte>(v));
        c.picture.type = ag4::PictureType::Other;
        c.picture.mime = "image/jpeg";
        c.picture.format = ag4::ImageFormat::Jpeg;
        return c;
    }
    c.bytes = fuzz_png();
    c.picture.type = ag4::PictureType::FrontCover;
    c.picture.mime = "image/png";
    c.picture.format = ag4::ImageFormat::Png;
    c.picture.width = 1;
    c.picture.height = 1;
    c.picture.depth = 32;
    return c;
}

// The item key of a picture in the tag `type` (P5; since A3 wherever the tag stands), or nullptr where the API refuses an add.
// `ogg`: in an Ogg file, whose Vorbis comment takes pictures too.
inline const char* picture_key_of(ag4::TagType type, bool ogg = false) {
    if (ogg && type == ag4::TagType::VorbisComment) return "METADATA_BLOCK_PICTURE";
    const bool v2 = type == ag4::TagType::Id3v2_2 || type == ag4::TagType::Id3v2_3 || type == ag4::TagType::Id3v2_4 || type == ag4::TagType::Id3v2InContainer;
    if (v2) return "APIC";
    if (type == ag4::TagType::Ape2) return "Cover Art (Front)";
    if (type == ag4::TagType::FlacPictures) return "PICTURE";
    if (type == ag4::TagType::Mp4Ilst) return "covr";
    if (type == ag4::TagType::Mp4Mdta) return "com.apple.quicktime.artwork";
    if (type == ag4::TagType::Asset3gpp) return "thmb";
    return nullptr;
}

inline bool same_ascii_no_case(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    return true;
}

// P8 on the tag of the model: a live item holds the place of the fuzz picture (an APIC or PIC of the description "fuzz", an APE item of the key in any case).
inline bool picture_place_held(const ag4::TagInstance& t, const char* key) {
    for (const ag4::Item& i : t.items) {
        if (std::string(key) == "APIC" && (i.key == "APIC" || i.key == "PIC") && i.description == "fuzz") return true;
        if (t.type == ag4::TagType::Ape2 && same_ascii_no_case(i.key, key)) return true;
    }
    return false;
}

// The rating and the ReplayGain, where two bits of byte 0 meet: a rating (with bit 6 one that is no byte: ID3v2 refuses it, the others take it), a gain, removals.
inline std::vector<ag4::FieldEdit> rating_edits(uint8_t c0) {
    std::vector<ag4::FieldEdit> out;
    if ((c0 & 0x81) == 0x81) out.push_back({ag4::Field::Rating, std::string((c0 & 0x40) ? "4.5" : "196")});
    if ((c0 & 0x44) == 0x44) out.push_back({ag4::Field::ReplayGainTrack, std::string("-6.50 dB")});
    if ((c0 & 0x28) == 0x28) out.push_back({ag4::Field::ReplayGainAlbum, std::nullopt});
    if ((c0 & 0xA8) == 0x28) out.push_back({ag4::Field::Rating, std::nullopt});
    return out;
}
inline void add_rating_edits(ag4::EditSet& edits, uint8_t c0) {
    for (const ag4::FieldEdit& f : rating_edits(c0)) {
        if (f.value) edits.set(f.field, *f.value);
        else edits.remove(f.field);
    }
}

inline ag4::TagEdits make_tag_edits(const ag4::FileModel& model, uint8_t c0, uint8_t c1, uint8_t c2 = 0, ag4::TagEdits e = {}) {
    uint64_t provisional = uint64_t{1} << 40;
    // the tag byte 1 chooses; in an MP4 file one of those the API changes (all but the chapters), and without the bits 3 and 4 of byte 2 only the ilst and the tags
    // around the boxes, as before step 8b, so that an input keeps its meaning
    const ag4::TagInstance* chosen = model.tags.empty() ? nullptr : &model.tags[c1 % model.tags.size()];
    if (model.format.container == ag4::Container::Mp4) {
        std::vector<const ag4::TagInstance*> writable;
        for (const ag4::TagInstance& t : model.tags)
            if (t.type == ag4::TagType::Mp4Ilst || ag4::mp4_outer_tag(t) || ((c2 & 0x18) && ag4::mp4_box_tag(t.type))) writable.push_back(&t);
        chosen = writable.empty() ? nullptr : writable[c1 % writable.size()];
    }
    if (chosen) {
        const ag4::TagInstance& t = *chosen;
        // the API refuses a field or item change of the run of pictures (P10, step 5 P1: only its blocks are removed) and of the fixed fields of bext, cart and DISP (P11)
        // the API refuses every field and item of a Lyrics3 tag (they wait for their writer), in every container, so nothing is changed in a Lyrics3 tag but its
        // removal (found by the first 10-minute run of step 5, when AG4_INTERNAL became a finding on every per-tag route: before it, only the AIFF route had
        // the rule); an AIFF model: the API turns an item of an ID3v1 tag into a field change, so the item calls are not made to an ID3v1 tag
        const bool aiff_model = model.format.container == ag4::Container::Aiff;
        const bool lyrics3 = t.type == ag4::TagType::Lyrics3v1 || t.type == ag4::TagType::Lyrics3v2;
        const bool run = t.type == ag4::TagType::FlacPictures;
        const bool pictures = run || t.type == ag4::TagType::RiffBext || t.type == ag4::TagType::RiffCart || t.type == ag4::TagType::RiffDisp || lyrics3;
        const bool id3v1_items = aiff_model && t.type == ag4::TagType::Id3v1;
        if ((c0 & 0x01) && !pictures) e.append(t.id, ag4::FieldEdit{ag4::Field::Title, std::string("Title")});
        for (const ag4::FieldEdit& f : pictures ? std::vector<ag4::FieldEdit>() : rating_edits(c0)) {
            try {   // as the API asks before it takes the call
                ag4::check_field_of_tag(t.type, ag4::TagFlavour{}, f.field, f.value ? &*f.value : nullptr);
            } catch (const ag4::Failure&) {
                continue;
            }
            e.append(t.id, f);
        }
        if ((c0 & 0x02) && !pictures && !id3v1_items) {
            ag4::ItemChange c;
            c.op = ag4::ItemOp::SetText;
            c.target = ++provisional;
            const bool ape = t.type == ag4::TagType::Ape1 || t.type == ag4::TagType::Ape2;
            const bool vorbis = t.type == ag4::TagType::VorbisComment;
            const bool info = t.type == ag4::TagType::RiffInfo;
            const bool aiff_text = t.type == ag4::TagType::AiffText;
            const bool ilst = t.type == ag4::TagType::Mp4Ilst;
            const bool udta = t.type == ag4::TagType::Mp4Udta, asset = t.type == ag4::TagType::Asset3gpp, mdta = t.type == ag4::TagType::Mp4Mdta;
            c.key = udta ? "\xC2\xA9" "tst" : asset ? "dscp" : mdta ? "ag4.test" : ilst ? "----:ag4:Test" : vorbis ? "AG4TEST" : ape ? "AG4Test" : info ? "AG4T" : aiff_text ? "ANNO" : "TXXX";   // a key the tag type takes
            if (!ape && !vorbis && !info && !aiff_text && !ilst && !udta && !asset && !mdta) c.description = "d";
            c.text = "value";
            e.append(t.id, c);
        }
        if ((c0 & 0x04) && ((!pictures && !id3v1_items) || (run && !t.damaged))) {   // a block of a run: P1 of step 5 (a damaged run is refused, rule 9)
            // a Vorbis comment: the first item with a key (the vendor string has none and is never removed)
            const auto first = std::find_if(t.items.begin(), t.items.end(), [&](const ag4::Item& i) { return t.type != ag4::TagType::VorbisComment || !i.key.empty(); });
            if (first != t.items.end()) {
                ag4::ItemChange c;
                c.op = ag4::ItemOp::Remove;
                c.target = first->id;
                e.append(t.id, c);
                e.note_removed_item(c.target);
            }
        }
        // step 5: an added picture where P5 allows it, and the removal of the first picture item
        if (c2 & 0x40) {
            const char* key = t.damaged ? nullptr : picture_key_of(t.type, model.format.container == ag4::Container::Ogg);
            if (key && !picture_place_held(t, key)) e.append(t.id, fuzz_picture(++provisional, key));
        }
        if ((c2 & 0x80) && !t.damaged && !pictures && !id3v1_items && !lyrics3) {
            const auto first = std::find_if(t.items.begin(), t.items.end(), [&](const ag4::Item& i) { return i.kind == ag4::ItemKind::Picture && !e.item_removed(i.id); });
            if (first != t.items.end()) {
                ag4::ItemChange c;
                c.op = ag4::ItemOp::Remove;
                c.target = first->id;
                e.append(t.id, c);
                e.note_removed_item(c.target);
            }
        }
        if ((c2 & 0x80) && run && !t.damaged) {   // a PICTURE block of the run: its first one that is not removed yet
            const auto first = std::find_if(t.items.begin(), t.items.end(), [&](const ag4::Item& i) { return !e.item_removed(i.id); });
            if (first != t.items.end()) {
                ag4::ItemChange c;
                c.op = ag4::ItemOp::Remove;
                c.target = first->id;
                e.append(t.id, c);
                e.note_removed_item(c.target);
            }
        }
    }
    // a new tag of this set that takes a picture gets one with bit 6 of byte 2 (P5: a new ID3v2 or APE v2 tag of a file with its tags around the audio, a new id3/ID3 chunk)
    const auto with_picture = [&](uint64_t id, ag4::TagType type) {
        if (!(c2 & 0x40)) return;
        if (const char* key = picture_key_of(type))
            e.append(id, fuzz_picture(++provisional, key));
    };
    const auto add = [&](ag4::TagType type) {
        // the C API refuses a type the file holds (all ID3v2 versions count as one), so such a state is not reachable
        for (const ag4::TagInstance& t : model.tags) {
            const bool v2 = t.type == ag4::TagType::Id3v2_2 || t.type == ag4::TagType::Id3v2_3 || t.type == ag4::TagType::Id3v2_4;
            const bool want_v2 = type == ag4::TagType::Id3v2_3 || type == ag4::TagType::Id3v2_4;
            const bool ape_held = t.type == ag4::TagType::Ape1 || t.type == ag4::TagType::Ape2;
            if (t.type == type || (v2 && want_v2) || (type == ag4::TagType::Ape2 && ape_held)) return;   // a file holding APE v1 or v2 gets no new APE tag
        }
        for (const ag4::TagEdit& t : e.tags())   // nor a second new tag of a type
            if (t.new_type == type || (ag4::is_id3v2(t.new_type) && ag4::is_id3v2(type))) return;
        const uint64_t id = (uint64_t{1} << 41) + static_cast<uint64_t>(type);
        e.add_new(id, type);
        e.append(id, ag4::FieldEdit{ag4::Field::Title, std::string("New")});
        with_picture(id, type);
    };
    if (model.format.container == ag4::Container::Flac) {
        const bool has_comment = std::any_of(model.tags.begin(), model.tags.end(), [](const ag4::TagInstance& t) { return t.type == ag4::TagType::VorbisComment; });
        if ((c0 & 0xB8) && !has_comment) {   // a file with a comment gets no new one (P10)
            const uint64_t id = (uint64_t{1} << 41) + static_cast<uint64_t>(ag4::TagType::VorbisComment);
            e.add_new(id, ag4::TagType::VorbisComment);
            e.append(id, ag4::FieldEdit{ag4::Field::Title, std::string("New")});
        }
        // P13: a new run of PICTURE blocks with the picture, where the file holds no run
        const bool has_run = std::any_of(model.tags.begin(), model.tags.end(), [](const ag4::TagInstance& t) { return t.type == ag4::TagType::FlacPictures; });
        if ((c2 & 0x40) && !has_run) {
            const uint64_t id = (uint64_t{1} << 41) + static_cast<uint64_t>(ag4::TagType::FlacPictures);
            e.add_new(id, ag4::TagType::FlacPictures);
            e.append(id, fuzz_picture(++provisional, "PICTURE"));
        }
    } else if (model.format.container == ag4::Container::Wav || model.format.container == ag4::Container::Rifx || model.format.container == ag4::Container::Rf64 ||
               model.format.container == ag4::Container::Bw64) {
        const auto holds = [&](ag4::TagType type) { return std::any_of(model.tags.begin(), model.tags.end(), [&](const ag4::TagInstance& t) { return t.type == type; }); };
        if (c0 & 0xB8) {
            const ag4::TagType type = !holds(ag4::TagType::RiffInfo) ? ag4::TagType::RiffInfo : ag4::TagType::Id3v2_3;
            if (type == ag4::TagType::RiffInfo || !holds(ag4::TagType::Id3v2InContainer)) {
                const uint64_t id = (uint64_t{1} << 41) + static_cast<uint64_t>(type);
                e.add_new(id, type);
                e.append(id, ag4::FieldEdit{ag4::Field::Title, std::string("New")});
                with_picture(id, type);
            }
        }
    } else if (model.format.container == ag4::Container::Aiff) {
        const auto holds = [&](ag4::TagType type) { return std::any_of(model.tags.begin(), model.tags.end(), [&](const ag4::TagInstance& t) { return t.type == type; }); };
        if (c0 & 0xB8) {
            const ag4::TagType type = !holds(ag4::TagType::AiffText) ? ag4::TagType::AiffText : ag4::TagType::Id3v2_3;
            if (type == ag4::TagType::AiffText || !holds(ag4::TagType::Id3v2InContainer)) {
                const uint64_t id = (uint64_t{1} << 41) + static_cast<uint64_t>(type);
                e.add_new(id, type);
                e.append(id, ag4::FieldEdit{ag4::Field::Title, std::string("New")});
                with_picture(id, type);
            }
        }
    } else {   // MPEG audio, Monkey's Audio, WavPack, TTA, Musepack, raw AAC, MP4 (the tags around the boxes), Ogg (those around the pages)
        if (c0 & 0x08) add(ag4::TagType::Id3v1);
        if (c0 & 0x10) add(ag4::TagType::Id3v2_3);
        if (c0 & 0x20) add(ag4::TagType::Id3v2_4);
        if (c0 & 0x80) add(ag4::TagType::Ape2);
    }
    if ((c0 & 0x40) && chosen) e.remove_tag(chosen->id);
    return e;
}

// "The caller decides" (A5 to A9 and B1 of docs/formats/tag-level-writing.md): the calls that were refused before it, behind the other
// changes, in every tag that takes them, of the model or new.  `calls` (0: all): bit 0 a picture of a format AG4 does not know, bit 1 a linked picture, bit 2 an
// APIC (an APE cover item) by its bytes, bit 3 a TIT2 by its bytes, bit 4 a picture field of a Vorbis comment, bit 5 empty values in an APE tag.  `odd`: an APIC
// of an empty link, a TIT2 no text can be read from, and a further value behind the empty one.
// `boxes`: also the kinds of step 8b in an MP4 file.
inline void add_caller_decides(const ag4::FileModel& model, ag4::TagEdits& e, uint8_t calls, bool odd, bool boxes = false) {
    if (calls == 0) calls = 0x3F;
    uint64_t provisional = uint64_t{1} << 42;
    const auto bytes_from = [](std::string_view s) {
        const auto b = std::as_bytes(std::span(s));
        return std::vector<std::byte>(b.begin(), b.end());
    };
    struct Tag {
        uint64_t id;
        ag4::TagType type;
        const ag4::TagInstance* tag;   // nullptr: a new one
    };
    const ag4::Container k = model.format.container;
    std::vector<Tag> tags;
    for (const ag4::TagInstance& t : model.tags) {
        const ag4::TagEdit* edit = e.find(t.id);
        if (k == ag4::Container::Mp4 && t.type != ag4::TagType::Mp4Ilst && !ag4::mp4_outer_tag(t) && !(boxes && ag4::mp4_box_tag(t.type))) continue;
        if (!t.damaged && !(edit && edit->removed)) tags.push_back({t.id, t.type, &t});
    }
    const bool around_audio = k == ag4::Container::MpegAudio || k == ag4::Container::Flac || ag4::is_ape_audio(k) || ag4::is_aac(k) || k == ag4::Container::Tta || k == ag4::Container::Musepack || k == ag4::Container::Mp4 || k == ag4::Container::Ogg;   // there a new ID3v2 tag is one, else a chunk
    for (const ag4::TagEdit& t : e.tags())
        if (t.new_type != ag4::TagType::None) tags.push_back({t.tag_id, ag4::is_id3v2(t.new_type) && !around_audio ? ag4::TagType::Id3v2InContainer : t.new_type, nullptr});
    for (const Tag& t : tags) {
        const bool v2 = ag4::is_id3v2(t.type) || t.type == ag4::TagType::Id3v2InContainer, ape = ag4::is_ape(t.type), flac = t.type == ag4::TagType::FlacPictures;
        const auto held = [&](const char* key) { return t.tag && std::any_of(t.tag->items.begin(), t.tag->items.end(), [&](const ag4::Item& i) { return same_ascii_no_case(i.key, key); }); };
        const auto described = [&](const char* description) {
            return t.tag && std::any_of(t.tag->items.begin(), t.tag->items.end(), [&](const ag4::Item& i) { return i.description == description; });
        };
        const auto set = [&](ag4::ItemOp op, const char* key, std::string text, std::vector<std::byte> bytes) -> ag4::ItemChange {
            ag4::ItemChange c;
            c.op = op;
            c.target = ++provisional;
            c.key = key;
            c.text = std::move(text);
            c.bytes = std::move(bytes);
            return c;
        };
        if (t.type == ag4::TagType::Mp4Ilst) {   // step 8a: a cover of an unknown format and one by its bytes, the gapless data (S14), numbers, a tempo, a further value
            if (calls & 0x01) {
                ag4::ItemChange c = set(ag4::ItemOp::AddPicture, "covr", {}, bytes_from("no format AG4 knows"));
                c.picture.type = ag4::PictureType::FrontCover;
                c.notes.emplace_back("the format of the picture was not recognised");
                e.append(t.id, std::move(c));
            }
            if (calls & 0x04) e.append(t.id, set(ag4::ItemOp::SetBytes, odd ? "covr" : "0x00000001", {}, bytes_from(odd ? "" : "x")));
            if (calls & 0x08) e.append(t.id, set(ag4::ItemOp::SetText, "----:com.apple.iTunes:iTunSMPB", odd ? " 00000000 00000840 000001C0 0000000000000BC0" : "x", {}));
            if (calls & 0x10) e.append(t.id, ag4::FieldEdit{ag4::Field::Track, std::string(odd ? "7/70000" : "7/9")});
            if (calls & 0x20) e.append(t.id, set(ag4::ItemOp::SetText, "tmpo", odd ? "300" : "128", {}));
            continue;
        }
        if (t.type == ag4::TagType::Mp4Udta) {   // step 8b: a language of each kind, bytes, the date, a removed field
            const auto in = [](ag4::ItemChange c, const char* language) {
                c.language = language;
                return c;
            };
            if (calls & 0x01) e.append(t.id, in(set(ag4::ItemOp::SetText, "\xC2\xA9" "nam", "Titel", {}), odd ? "mac:2" : "ger"));
            if (calls & 0x02) e.append(t.id, in(set(ag4::ItemOp::SetText, "\xC2\xA9" "nam", "Titre", {}), "fre"));
            if (calls & 0x04) e.append(t.id, set(ag4::ItemOp::SetBytes, "\xC2\xA9" "raw", {}, bytes_from(odd ? std::string_view("\0\x0Bx", 3) : std::string_view("\x55\xC4", 2))));
            if (calls & 0x08) e.append(t.id, ag4::FieldEdit{ag4::Field::Date, std::string("2026-12-25")});
            if (calls & 0x10) e.append(t.id, ag4::FieldEdit{odd ? ag4::Field::Title : ag4::Field::Artist, std::nullopt});
            if (calls & 0x20) e.append(t.id, set(ag4::ItemOp::SetText, "0xA9000102", odd ? "" : "x", {}));
            continue;
        }
        if (t.type == ag4::TagType::Asset3gpp) {   // step 8b: keywords, a language, the bytes of a box, the album beside its track, the numbers
            if (calls & 0x01) {
                ag4::ItemChange c = set(ag4::ItemOp::SetText, "kywd", "one", {});
                ag4::ItemChange more;
                more.op = ag4::ItemOp::AppendText;
                more.target = c.target;
                more.text = odd ? "" : "two";
                e.append(t.id, std::move(c));
                e.append(t.id, std::move(more));
            }
            if (calls & 0x02) {
                ag4::ItemChange c = set(ag4::ItemOp::SetText, "titl", "Titel", {});
                c.language = "ger";
                e.append(t.id, std::move(c));
            }
            if (calls & 0x04) e.append(t.id, set(ag4::ItemOp::SetBytes, odd ? "yrrc" : "titl", {}, bytes_from(odd ? "\x07\xEA" : std::string_view("\x15\xC7T\0", 4))));
            if (calls & 0x08) e.append(t.id, set(ag4::ItemOp::SetText, "albm", "Album", {}));
            if (calls & 0x10) e.append(t.id, ag4::FieldEdit{ag4::Field::Year, std::string("2026")});
            if (calls & 0x20) e.append(t.id, ag4::FieldEdit{odd ? ag4::Field::Title : ag4::Field::Comment, std::nullopt});
            continue;
        }
        if (t.type == ag4::TagType::Mp4Mdta) {   // step 8b: a cover of an unknown format, bytes, numbers, a pair, a second value, a removed field
            if (calls & 0x01) {
                ag4::ItemChange c = set(ag4::ItemOp::AddPicture, "com.apple.quicktime.artwork", {}, bytes_from("no format AG4 knows"));
                c.picture.type = ag4::PictureType::FrontCover;
                c.notes.emplace_back("the format of the picture was not recognised");
                e.append(t.id, std::move(c));
            }
            if (calls & 0x02) {
                ag4::ItemChange c = set(ag4::ItemOp::SetText, "com.apple.quicktime.keywords", "one", {});
                ag4::ItemChange more;
                more.op = ag4::ItemOp::AppendText;
                more.target = c.target;
                more.text = "two";
                e.append(t.id, std::move(c));
                e.append(t.id, std::move(more));
            }
            if (calls & 0x04) e.append(t.id, set(ag4::ItemOp::SetBytes, odd ? "com.apple.quicktime.artwork" : "ag4.bytes", {}, bytes_from(odd ? "" : "x")));
            if (calls & 0x08) e.append(t.id, set(ag4::ItemOp::SetText, odd ? "com.apple.quicktime.rating.user" : "com.apple.quicktime.location.role", odd ? "3.5" : "1", {}));
            if (calls & 0x10) e.append(t.id, ag4::FieldEdit{ag4::Field::Track, std::string("7/9")});
            if (calls & 0x20) e.append(t.id, ag4::FieldEdit{odd ? ag4::Field::Title : ag4::Field::Date, std::nullopt});
            continue;
        }
        const char* const picture_key = picture_key_of(t.type, k == ag4::Container::Ogg);
        for (const bool link : {false, true}) {
            if (!picture_key || !(calls & (link ? 0x02 : 0x01)) || (link && ape)) continue;
            const char* const description = link ? "link" : "unknown";
            const char* const key = ape ? "Cover Art (Back)" : picture_key;
            if (ape ? held(key) : !flac && described(description)) continue;
            ag4::ItemChange c = set(ag4::ItemOp::AddPicture, key, {}, bytes_from(link ? "http://x/" : "\xFF\x0A no format AG4 knows"));
            c.description = description;
            c.picture.type = ag4::PictureType::BackCover;
            c.picture.mime = link ? "-->" : flac ? "application/octet-stream" : "image/";
            c.notes.emplace_back("the format of the picture was not recognised");
            e.append(t.id, std::move(c));
        }
        if ((calls & 0x04) && v2 && !described("raw")) {
            ag4::ItemChange c = set(ag4::ItemOp::SetBytes, "APIC", {}, bytes_from(odd ? std::string_view("\0-->\0\xFFraw\0", 10) : std::string_view("\0image/x\0\x05raw\0data", 18)));
            c.description = "raw";   // both can be read (the call refuses others): the odd one is a link to nothing of a picture type that does not exist
            e.append(t.id, std::move(c));
        }
        if ((calls & 0x04) && t.type == ag4::TagType::Ape2 && !held("Cover Art (Icon)")) e.append(t.id, set(ag4::ItemOp::SetBytes, "Cover Art (Icon)", {}, bytes_from(odd ? "no name" : "x")));
        if ((calls & 0x08) && v2) {
            ag4::ItemChange c = set(ag4::ItemOp::SetBytes, "TIT2", {}, bytes_from(odd ? std::string_view("\x09?", 2) : std::string_view("\0Raw", 4)));
            if (!odd) c.values = std::vector<std::string>{"Raw"};
            if (t.tag)
                for (const ag4::Item& i : t.tag->items)
                    if ((i.key == "TIT2" || i.key == "TT2") && !e.item_removed(i.id)) {   // the call finds the frame of the key
                        c.target = i.id;
                        break;
                    }
            e.append(t.id, std::move(c));
        }
        if ((calls & 0x10) && t.type == ag4::TagType::VorbisComment) {
            const bool opaque = t.tag && std::any_of(t.tag->items.begin(), t.tag->items.end(), [](const ag4::Item& i) { return i.kind == ag4::ItemKind::Opaque; });
            if (!opaque) e.append(t.id, set(ag4::ItemOp::SetText, "METADATA_BLOCK_PICTURE", odd ? "no base64" : "AAAA", {}));
        }
        if ((calls & 0x20) && ape) {
            e.append(t.id, ag4::FieldEdit{ag4::Field::Album, std::string()});
            e.append(t.id, ag4::FieldEdit{ag4::Field::Track, std::string()});
            if (!held("AG4Empty")) {
                ag4::ItemChange c = set(ag4::ItemOp::SetText, "AG4Empty", {}, {});
                const uint64_t id = c.target;
                e.append(t.id, std::move(c));
                if (odd) {
                    ag4::ItemChange more;
                    more.op = ag4::ItemOp::AppendText;
                    more.target = id;
                    more.text = "x";
                    e.append(t.id, std::move(more));
                }
            }
            if (t.type == ag4::TagType::Ape2 && !held("AG4Data")) e.append(t.id, set(ag4::ItemOp::SetBytes, "AG4Data", {}, {}));
        }
    }
}

// A9: a new APE v1 tag in a file with its tags around the audio, unless an APE tag stays or this set makes one.
inline void add_new_ape1(const ag4::FileModel& model, ag4::TagEdits& e) {
    const ag4::Container k = model.format.container;
    if (k != ag4::Container::MpegAudio && !ag4::is_ape_audio(k) && !ag4::is_aac(k) && k != ag4::Container::Tta && k != ag4::Container::Musepack && k != ag4::Container::Mp4 && k != ag4::Container::Ogg && k != ag4::Container::Asf) return;
    for (const ag4::TagInstance& t : model.tags)
        if (const ag4::TagEdit* edit = e.find(t.id); ag4::is_ape(t.type) && !(edit && edit->removed)) return;
    for (const ag4::TagEdit& t : e.tags())
        if (ag4::is_ape(t.new_type)) return;
    const uint64_t id = (uint64_t{1} << 41) + static_cast<uint64_t>(ag4::TagType::Ape1);
    e.add_new(id, ag4::TagType::Ape1);
    e.append(id, ag4::FieldEdit{ag4::Field::Title, std::string("New v1")});
}

// Step 10: calls on the attribute objects of an ASF file, drawn from `seed`: up to eight changes in each object the file holds or that is made new.  As the API does
// (mp4_live), each change is tried on the codec with the changes before it, and one that is refused is left out.
inline void add_asf_changes(const ag4::FileModel& model, const ag4::ByteSource& src, const ag4::Limits& limits, ag4::TagEdits& e, uint32_t seed) {
    const auto draw = [&](uint32_t below) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 16) % below;
    };
    static const char* const keys[] = {"Title", "Author", "Description", "WM/Genre", "WM/GenreID", "WM/TrackNumber", "WM/Track", "WM/PartOfSet", "WM/Year", "IsVBR", "WM/SharedUserRating",
                                       "WM/EncodingTime", "WM/WMContentID", "WM/MCDI", "WM/Picture", "A", "Same", "Mood"};
    static const char* const texts[] = {"", "0", "1", "7/12", "70000", "Jazz", "00112233-4455-6677-8899-AABBCCDDEEFF", "caf\xC3\xA9 \xF0\x9F\x98\x80"};
    static const char* const languages[] = {"", "", "en-US", "de", "nl"};
    static const uint32_t lengths[] = {1, 22, 23, 24, 25, 40, 300, 5000, 32767};
    const ag4::AsfLanguages known = ag4::map_asf_header(src, model, limits).languages;
    uint64_t next = uint64_t{1} << 46;
    const auto text = [&] { return draw(3) == 0 ? std::string(lengths[draw(9)], 'x') : std::string(texts[draw(8)]); };
    for (const ag4::TagType type : {ag4::TagType::AsfContent, ag4::TagType::AsfExtended, ag4::TagType::AsfMetadata, ag4::TagType::AsfMetadataLibrary}) {
        const ag4::AsfAttributeObject which = *ag4::asf_attribute_object(type);
        struct Target {
            uint64_t id;
            const ag4::TagInstance* tag;
        };
        std::vector<Target> targets;
        bool stays = false;
        for (const ag4::TagInstance& t : model.tags) {
            if (t.type != type) continue;
            if (draw(5) == 0) {
                e.remove_tag(t.id);
                continue;
            }
            stays = true;
            if (!t.damaged) targets.push_back({t.id, &t});
        }
        if (!stays && draw(2) == 0) {
            const uint64_t id = (uint64_t{1} << 41) + static_cast<uint64_t>(type);
            e.add_new(id, type);
            targets.push_back({id, nullptr});
        }
        for (const Target& t : targets) {
            std::vector<ag4::TagChange> done;
            std::vector<ag4::Mp4LiveItem> live;
            const auto attempt = [&](ag4::TagChange change) {
                done.push_back(std::move(change));
                try {
                    live = ag4::asf_live_attributes(which, t.tag, src, done, known, limits);
                } catch (const ag4::Failure& f) {
                    if (f.status() == AG4_INTERNAL) throw std::logic_error(std::string("asf_live_attributes answered Internal: ") + f.what());
                    done.pop_back();
                }
            };
            if (t.tag == nullptr) live.clear();
            else attempt(ag4::FieldEdit{ag4::Field::Isrc, std::nullopt});   // shows what the object holds
            const uint32_t count = draw(9);
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t kind = draw(8);
                if (kind < 3) {
                    const auto field = static_cast<ag4::Field>(1 + draw(20));
                    std::optional<std::string> value;
                    if (draw(4) != 0) value = text();
                    try {
                        ag4::asf_check_field(which, field, value ? &*value : nullptr);
                    } catch (const ag4::Failure&) {
                        continue;
                    }
                    attempt(ag4::FieldEdit{field, value});
                    continue;
                }
                ag4::ItemChange c;
                c.target = next++;
                if (kind < 6) {
                    c.op = kind == 5 ? ag4::ItemOp::SetBytes : ag4::ItemOp::SetText;
                    c.key = keys[draw(18)];
                    c.language = languages[draw(5)];
                    if (kind == 5 && ag4::asf_is_picture_key(c.key)) continue;   // bytes over a picture name it: left to the calls of the API
                    if (kind == 5) c.bytes.resize(lengths[draw(9)]);
                    else c.text = text();
                } else if (kind == 6) {
                    if (which == ag4::AsfAttributeObject::Content) continue;
                    c = fuzz_picture(c.target, "WM/Picture");
                    if (draw(4) == 0) c.bytes.resize(70000);
                } else {
                    if (live.empty()) continue;
                    const ag4::Mp4LiveItem& item = live[draw(static_cast<uint32_t>(live.size()))];
                    if (item.ids.empty()) continue;
                    static const ag4::ItemOp ops[] = {ag4::ItemOp::Remove, ag4::ItemOp::AppendText, ag4::ItemOp::ReplaceText};
                    c.op = ops[ag4::asf_is_picture_key(item.key) ? 0 : draw(3)];
                    c.target = item.ids.front();
                    if (c.op != ag4::ItemOp::Remove) c.text = text();
                }
                attempt(std::move(c));
            }
            for (ag4::TagChange& c : done) e.append(t.id, std::move(c));
        }
    }
}

// Step 9: in an Ogg file a new Vorbis comment where the old one is removed (bit 0 of `kinds` removes it first), and in a FLAC stream a new run of PICTURE blocks
// where none stays (bit 1 removes those there are), with one or two pictures.
inline void add_new_ogg_tags(const ag4::FileModel& model, ag4::TagEdits& e, uint8_t kinds) {
    const auto stays = [&](ag4::TagType type, bool remove) {
        bool any = false;
        for (const ag4::TagInstance& t : model.tags) {
            const ag4::TagEdit* edit = t.type == type ? e.find(t.id) : nullptr;
            if (t.type != type || (edit && edit->removed)) continue;
            if (remove) e.remove_tag(t.id);
            else any = true;
        }
        return any;
    };
    const bool comment = std::any_of(model.tags.begin(), model.tags.end(), [](const ag4::TagInstance& t) { return t.type == ag4::TagType::VorbisComment; });
    if (comment && !stays(ag4::TagType::VorbisComment, (kinds & 0x01) != 0)) {
        const uint64_t id = (uint64_t{1} << 41) + static_cast<uint64_t>(ag4::TagType::VorbisComment);
        e.add_new(id, ag4::TagType::VorbisComment);
        e.append(id, ag4::FieldEdit{ag4::Field::Title, std::string((kinds & 0x04) ? 70000 : 3, 'n')});
        if (kinds & 0x08) e.append(id, fuzz_picture(uint64_t{1} << 44, "METADATA_BLOCK_PICTURE"));
    }
    if (model.format.codec == ag4::Codec::Flac && !stays(ag4::TagType::FlacPictures, (kinds & 0x02) != 0)) {
        const uint64_t id = (uint64_t{1} << 41) + static_cast<uint64_t>(ag4::TagType::FlacPictures);
        e.add_new(id, ag4::TagType::FlacPictures);
        for (uint64_t i = 0; i < 1u + ((kinds >> 4) & 1u); ++i) e.append(id, fuzz_picture((uint64_t{1} << 45) + i, "PICTURE"));
    }
}

// Step 8a: new iTunes metadata of the movie, unless it holds some that stay; with `value` a title, else nothing (a tag without an item is not written).
inline void add_new_ilst(const ag4::FileModel& model, ag4::TagEdits& e, bool value, bool picture) {
    const ag4::TagInstance* held = ag4::mp4_movie_list(model);
    if (const ag4::TagEdit* edit = held ? e.find(held->id) : nullptr; held && !(edit && edit->removed)) return;
    const uint64_t id = (uint64_t{1} << 41) + static_cast<uint64_t>(ag4::TagType::Mp4Ilst);
    e.add_new(id, ag4::TagType::Mp4Ilst);
    if (value) e.append(id, ag4::FieldEdit{ag4::Field::Title, std::string("New")});
    if (picture) e.append(id, fuzz_picture(uint64_t{1} << 44, "covr"));
}

// Step 8b: every tag inside the boxes removed (bit 5 of `kinds`), then new ones (bit 0 user data, bit 1 3GPP boxes, bit 2 mdta, bit 3 ID32, bit 4 the ilst; none: the
// first three), each where ag4_add_tag would make one: check_new_mp4_tag says so, and never with AG4_INTERNAL.
inline void add_new_mp4_tags(const ag4::FileModel& model, const ag4::ByteSource& src, const ag4::ConfigValues& config, ag4::TagEdits& e, uint8_t kinds, bool picture) {
    if (kinds & 0x20)
        for (const ag4::TagInstance& t : model.tags)
            if (const ag4::TagEdit* edit = e.find(t.id); ag4::mp4_box_tag(t.type) && !(edit && edit->removed)) e.remove_tag(t.id);
    if ((kinds & 0x1F) == 0) kinds |= 0x07;
    static constexpr ag4::TagType types[] = {ag4::TagType::Mp4Udta, ag4::TagType::Asset3gpp, ag4::TagType::Mp4Mdta, ag4::TagType::Id3v2InContainer, ag4::TagType::Mp4Ilst};
    for (size_t k = 0; k < std::size(types); ++k) {
        if (!(kinds & (1u << k))) continue;
        try {
            ag4::check_new_mp4_tag(model, src, e, config, types[k]);
        } catch (const ag4::Failure& f) {
            if (f.status() == AG4_INTERNAL) throw std::logic_error(std::string("check_new_mp4_tag answered Internal: ") + f.what());
            continue;
        }
        const uint64_t id = (uint64_t{1} << 41) + static_cast<uint64_t>(types[k]);
        e.add_new(id, types[k]);
        e.append(id, ag4::FieldEdit{ag4::Field::Title, std::string("New")});
        if (const char* key = picture ? picture_key_of(types[k]) : nullptr) e.append(id, fuzz_picture((uint64_t{1} << 44) + k, key));
    }
}

// A2: new tags around a FLAC stream, and behind a WAV or AIFF form, of every type of which none stays.  `types` (0: ID3v1, APE v2 and ID3v2.3): bit 0 ID3v1,
// bit 1 APE v2, bit 2 APE v1, bit 3 ID3v2.3, bit 4 ID3v2.4 (the ID3v2 types only around a FLAC stream; in a form they mean the chunk), bit 5 without a value.
// The ID3v2 and APE v2 tags get a picture with `picture`.
inline void add_new_outer_tags(const ag4::FileModel& model, ag4::TagEdits& e, uint8_t types, bool picture) {
    if ((types & 0x1F) == 0) types |= 0x0B;
    const bool flac = model.format.container == ag4::Container::Flac;
    const auto same_type = [](ag4::TagType a, ag4::TagType b) { return a == b || (ag4::is_ape(a) && ag4::is_ape(b)) || (ag4::is_id3v2(a) && ag4::is_id3v2(b)); };
    uint64_t provisional = uint64_t{1} << 43;
    static constexpr ag4::TagType kinds[] = {ag4::TagType::Id3v1, ag4::TagType::Ape2, ag4::TagType::Ape1, ag4::TagType::Id3v2_3, ag4::TagType::Id3v2_4};
    for (size_t k = 0; k < std::size(kinds); ++k) {
        const ag4::TagType type = kinds[k];
        if (!(types & (1u << k)) || (ag4::is_id3v2(type) && !flac)) continue;
        const bool stays = std::any_of(model.tags.begin(), model.tags.end(), [&](const ag4::TagInstance& t) {
            const ag4::TagEdit* edit = e.find(t.id);
            return same_type(t.type, type) && !(edit && edit->removed);
        });
        bool made = false;
        for (const ag4::TagEdit& t : e.tags()) made = made || same_type(t.new_type, type);
        if (stays || made) continue;
        const uint64_t id = (uint64_t{1} << 41) + static_cast<uint64_t>(type);
        e.add_new(id, type);
        if (!(types & 0x20)) e.append(id, ag4::FieldEdit{ag4::Field::Title, std::string("New outer")});
        if (const char* key = picture ? picture_key_of(type) : nullptr) e.append(id, fuzz_picture(++provisional, key));
    }
}

// The mixed route of fuzz_write for FLAC files (step 6, plan 2026-11-14-set-field-as-client.md, 6a.4), MPEG audio files (6b.4), WAV files (6c.4) and AIFF files (6d.4): the C API allows field
// calls beside the calls per tag there: the general fields of byte 0 as on the field route, but with the Title "Field title" (the per-tag Title of make_tag_edits is "Title", so "later wins"
// shows in the bytes); with bit 5 of byte 2 also Date "2001-02-03" and TrackTotal "9" (the units Year/Date and Track/TrackTotal of P6 across the calls per tag).
// Bits 3-4 of byte 2 place them (1: all in front of the calls per tag, 2: all behind them, 3: the first half in front and the rest behind, two segments).
inline ag4::TagEdits make_mixed_flac_edits(const ag4::FileModel& model, uint8_t c0, uint8_t c1, uint8_t c2) {
    static const size_t lengths[] = {1, 40, 300, 5000};
    const auto long_text = [&](char fill) { return std::string(lengths[c1 & 3], fill); };
    ag4::EditSet fields;
    if (c0 & 0x01) fields.set(ag4::Field::Title, "Field title");
    if (c0 & 0x02) fields.set(ag4::Field::Artist, long_text('a'));
    if (c0 & 0x04) fields.set(ag4::Field::Comment, "caf\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x98\x80");
    if (c0 & 0x08) fields.remove(ag4::Field::Album);
    if (c0 & 0x10) fields.set(ag4::Field::Track, "7/12");
    if (c0 & 0x20) fields.remove(ag4::Field::Title);
    if (c0 & 0x40) fields.set(ag4::Field::Lyrics, long_text('l'));
    if (c0 & 0x80) fields.set(ag4::Field::Year, "2026");
    if (c2 & 0x20) {
        fields.set(ag4::Field::Date, "2001-02-03");
        fields.set(ag4::Field::TrackTotal, "9");
    }
    add_rating_edits(fields, c0);
    if (fields.empty()) fields.set(ag4::Field::Title, "Field title");
    const std::vector<ag4::FieldEdit>& list = fields.edits();
    const unsigned mode = (c2 >> 3) & 3;
    const size_t front = mode == 1 ? list.size() : mode == 2 ? 0 : (list.size() + 1) / 2;
    const auto replay = [](ag4::TagEdits& e, const ag4::FieldEdit& f) {
        if (f.value) e.set_field(f.field, *f.value);
        else e.remove_field(f.field);
    };
    ag4::TagEdits before;
    for (size_t i = 0; i < front; ++i) replay(before, list[i]);
    ag4::TagEdits e = make_tag_edits(model, c0, c1, c2, std::move(before));
    for (size_t i = front; i < list.size(); ++i) replay(e, list[i]);
    return e;
}

// The lists of the general fields for this input, chosen by `bits`: each tag of the format group in Write with one of the three modes, in Remove, or in neither.
inline void set_random_rules(ag4::ConfigValues& config, ag4::Container container, uint32_t bits) {
    const std::optional<ag4::RuleGroup> group = ag4::rule_group(container);
    if (!group) return;
    std::string write, remove;
    for (int t = 0; t <= static_cast<int>(ag4::RuleTag::Disp); ++t) {
        const std::string name = ag4::rule_tag_name(static_cast<ag4::RuleTag>(t));
        const auto fits = [&](ag4::RuleListKind kind, const std::string& text) {
            try {
                (void)ag4::parse_rule_list(*group, kind, "the list", text);
                return true;
            } catch (const ag4::Failure&) {
                return false;
            }
        };
        static const char* const modes[] = {"", ":create", ":fallback"};
        const uint32_t choice = (bits >> (t % 16)) % 5;   // neighbours share bits: the lists differ all the same
        const std::string entry = name + (choice < 3 ? modes[choice] : "");
        if (choice < 3 && fits(ag4::RuleListKind::Write, entry)) write += (write.empty() ? "" : ", ") + entry;
        else if (choice == 3 && fits(ag4::RuleListKind::Remove, name)) remove += (remove.empty() ? "" : ", ") + name;
    }
    const int32_t first = ag4::kFirstRuleOption + static_cast<int32_t>(*group) * 10;
    if (!(bits & 0x10000)) config.assign_string(first + static_cast<int32_t>(ag4::RuleListKind::Write), write.empty() ? "None" : write);
    config.assign_string(first + static_cast<int32_t>(ag4::RuleListKind::Remove), remove);
}

// Lines of a map, lists of one field and calls for named fields for this input, chosen by `bits`; nothing for a quarter of them.
inline void set_random_maps(ag4::ConfigValues& config, ag4::Container container, ag4::TagEdits& set, uint32_t bits) {
    uint32_t mix = bits * 2654435761u ^ (bits >> 7);
    const auto next = [&](uint32_t n) {
        mix = mix * 1664525u + 1013904223u;
        return (mix >> 16) % n;
    };
    if (next(4) == 0) return;
    static const char* const entries[][5] = {{"Id3v2", "TPE2", "TXXX:MOOD", "TMOO", "COMM:note"}, {"Ape", "Mood", "Title", "Ensemble", "Comment"},
        {"Id3v1", "COMMENT", "TITLE", "YEAR", "GENRE"}, {"VorbisComment", "MOOD", "DESCRIPTION", "TITLE", "Ensemble"}, {"Info", "IMUS", "INAM", "ICMT", "IMOO"},
        {"AiffText", "ANNO", "NAME", "COMT", "AUTH"}, {"Ilst", "----:com.apple.iTunes:MOOD", "\xC2\xA9nam", "\xC2\xA9wrt", "\xC2\xA9" "con"},
        {"Mdta", "com.example.mood", "com.apple.quicktime.title", "mood", "com.apple.quicktime.comment"}, {"Udta", "\xC2\xA9prf", "\xC2\xA9nam", "\xC2\xA9" "cmt", "\xC2\xA9inf"},
        {"Gpp3", "auth", "titl", "dscp", "cprt"}, {"Asf", "WM/Mood", "Title", "Description", "Mood"}};
    static const char* const groups[] = {"Mp3", "Aac", "Ape", "WavPack", "Flac", "Ogg", "Wav", "Aiff", "Mp4", "Asf", "Tta", "Musepack"};
    static const char* const fields[] = {"Title", "Artist", "Comment", "Year", "Track", "Mood", "Place", "Lyrics"};
    for (uint32_t left = next(6); left > 0; --left) {
        const auto& kind = entries[next(11)];
        std::string value;
        for (uint32_t n = 1 + next(3); n > 0; --n) {
            const uint32_t which = next(5);
            value += (value.empty() ? "" : ", ") + std::string(which == 4 ? "Default" : kind[1 + which]);
        }
        try {
            config.assign_field(std::string("Map.") + kind[0] + "." + fields[next(8)], value);
        } catch (const ag4::Failure&) {   // an entry twice in one line
        }
    }
    if (const std::optional<ag4::RuleGroup> group = ag4::rule_group(container); group && next(3) == 0) {
        for (int t = 0; t <= static_cast<int>(ag4::RuleTag::Disp); ++t) {
            if (next(4) != 0) continue;
            try {
                config.assign_field(std::string(groups[static_cast<size_t>(*group)]) + ".Write." + fields[next(8)], std::string(ag4::rule_tag_name(static_cast<ag4::RuleTag>(t))) + (next(2) ? ":create" : ""));
            } catch (const ag4::Failure&) {
            }
        }
    }
    for (uint32_t left = next(4); left > 0; --left) {
        const ag4::Field f = set.names().of(fields[5 + next(2)]);
        const uint32_t what = next(4);
        if (what == 0) set.remove_field(f);
        else set.set_field(f, what == 1 ? "" : what == 2 ? "calm" : std::string(300, 'm'));
    }
}

// The text of a configuration: what loads is saved and loaded again and must be the same.  A Failure is expected.
inline void fuzz_config(Bytes in) {
    expecting_failures([&] {
        ag4::ConfigValues values, again;
        const std::string_view text(reinterpret_cast<const char*>(in.data()), in.size());
        (void)ag4::load_text(values, text);
        const std::string saved = ag4::save_text(values);
        (void)ag4::load_text(again, saved);
        require(ag4::save_text(again) == saved, "config: the saved text gives another configuration");
    });
}

// Behind the ID3v2 tags in front of an input (a WAV file may have them, K1): the form starts there.
inline size_t behind_id3v2(Bytes in) {
    size_t form_at = 0;
    for (int tags = 0; tags < 8 && in.size() >= form_at + 10 && std::memcmp(in.data() + form_at, "ID3", 3) == 0; ++tags) {
        size_t size = 0;
        bool synchsafe = true;
        for (size_t i = 6; i < 10; ++i) {
            const uint8_t v = static_cast<uint8_t>(in[form_at + i]);
            synchsafe = synchsafe && v < 0x80;
            size = (size << 7) | (v & 0x7F);
        }
        if (!synchsafe) break;
        form_at += 10 + size + (static_cast<uint8_t>(in[form_at + 3]) == 4 && (static_cast<uint8_t>(in[form_at + 5]) & 0x10) ? 10 : 0);
    }
    return form_at;
}

// The input is a raw AAC file: an ADTS header or "ADIF" behind the ID3v2 tags, an APE tag at the start and up to 63 bytes of junk.
inline bool raw_aac_begins(Bytes in) {
    size_t at = behind_id3v2(in);
    const auto byte = [&](size_t i) { return i < in.size() ? static_cast<uint8_t>(in[i]) : uint8_t{0}; };
    const auto is = [&](const char* magic) { return in.size() >= at + 4 && std::memcmp(in.data() + at, magic, 4) == 0; };
    if (in.size() >= at + 32 && std::memcmp(in.data() + at, "APETAGEX", 8) == 0) {   // an APE tag at the start: its size counts what follows the header
        uint32_t size = 0;
        for (size_t i = 0; i < 4; ++i) size |= uint32_t{byte(at + 12 + i)} << (8 * i);
        if (size > in.size() - at - 32) return false;
        at += 32 + size;
    }
    for (const char* other : {"fLaC", "RIFF", "RIFX", "RF64", "BW64", "FORM", "MAC ", "wvpk"})
        if (is(other)) return false;
    for (size_t junk = 0; junk < 64; ++junk, ++at) {
        if (is("ADIF")) return true;
        if (byte(at) == 0xFF && (byte(at + 1) & 0xE0) == 0xE0) return (byte(at + 1) & 0xF6) == 0xF0;   // the layer bits are 0: no MPEG audio frame
    }
    return false;
}

// The first eight bytes choose the edits, the configuration and the fault; the rest is an MPEG audio file or, when it starts with "fLaC", a FLAC file
// (planner plan_flac_save, extension "flac") or, when it starts with RIFF, RIFX, RF64 or BW64, a WAVE file (planner plan_wav_save, extension "wav")
// or, when it starts with FORM, an AIFF or AIFF-C file (planner plan_aiff_save, extension "aiff"; the rest of the harness is shared)
// or, when it starts with "MAC " or "wvpk", a Monkey's Audio or WavPack file (plan_ape_audio_save, plan_ape_audio_tags, extension "ape" or "wv"; all of them also behind ID3v2 tags)
// or, when it starts with "TTA1", also behind ID3v2 tags, a TTA file (extension "tta"): plan_tta_tags on every route (step 11); no committed input starts so
// or, when it starts with "MPCK" or "MP+" and version 7, also behind ID3v2 tags, a Musepack file (extension "mpc"): plan_musepack_tags on every route (step 12), the chapters and the
// gain in the stream left alone, as the API does; no committed input starts so
// or, when it starts with an ADTS header or "ADIF", also behind ID3v2 tags, an APE tag and up to 63 bytes of junk (raw_aac_begins), a raw AAC file (extension "aac"): plan_aac_tags over make_tag_edits on every route,
// since the API takes no general fields there (step 7b, R1).
// or, when a box `ftyp` or `moov` stands at its start, also behind ID3v2 tags, an MP4 file (extension "m4a"): plan_mp4_tags on every route (step 8a); there bit 7 of byte 3 makes
// new iTunes metadata (add_new_ilst; with bit 5 of byte 2 without a value), and a new APE v1 tag when bit 5 of byte 2 is set too.
// Step 8b, in an MP4 file alone: bit 3 or 4 of byte 2 lets byte 1 choose among all its tags but the chapters, and bit 4 makes new tags inside the boxes (add_new_mp4_tags: bits 2-7
// of byte 1); no committed MP4 input has one of the two set.
// or, when it starts with "OggS", also behind ID3v2 tags, an Ogg file (extension "ogg"): plan_ogg_tags on every route (step 9); there bit 7 of byte 3 makes a new comment and a
// new run of PICTURE blocks (add_new_ogg_tags: bits 2-7 of byte 1), and a new APE v1 tag when bit 5 of byte 2 is set too.
// or, when it starts with the GUID of the Header Object, also behind ID3v2 tags, an ASF file (extension "wma"): plan_asf_tags on every route (step 10); the bytes 0, 1 and 4 seed the calls on
// its objects (add_asf_changes); bit 5 of byte 2 leaves the tags around them alone, and with bit 7 of byte 3 makes a new APE v1 tag.
//   0: which fields are set or removed (one bit each)        1: the length class of the long values
//   2: tag version (bit 0), text encoding (bits 1-2); on the per-tag route (below) bit 6 adds a picture and bit 7 removes one (make_tag_edits);
//      step 6: on the field route bit 3 has no meaning (it chose the frozen field path beside the planner until 6e); on the per-tag route bits 3-4
//      not both clear select the mixed route (make_mixed_flac_edits: field calls in front of, behind, or around the calls per tag) and bit 5 adds Date and
//      TrackTotal to its field calls, for MPEG input except the value 0x38 of bits 3-5 (the per-tag regression input tag_plus_in_a_frame_new_id3v1_structure.bin
//      has it and keeps its route; tests/data/fuzz/fuzz_write holds no AIFF input, so none changes its route)
//   3: strategy (bits 0-1), secondary tags (bits 2-3), verification (bit 4), sync to disk (bit 5)
//      "the caller decides", on the per-tag route only: bit 7 a new APE v1 tag (add_new_ape1), bit 6 the calls that were refused before it (add_caller_decides:
//      bits 2-7 of byte 1 choose them, 0 all; bit 0 of byte 1 the odd ones); no committed input of the per-tag route has one of the two set;
//      bit 7 of a FLAC, WAV or AIFF input (without a meaning there before A2): new tags around the stream or behind the form (add_new_outer_tags: bits 2-7 of byte 1)
//   4: ID3v2, FLAC and RIFF padding in 16-byte units                        5: maximum padding class (bits 0-1), the fault spec (bits 4-7)
//      bits 2-3 of byte 5 both clear select, for MP3 input, plan_mpeg_tags over make_tag_edits (bytes 0 and 1 choose the changes: with bit 7 of
//      byte 0 a new APE v2 tag, and bit 1 sets "AG4Test" in an APE tag instead of a TXXX) instead of plan_mpeg_save;
//      the same bits of a FLAC input (also behind ID3v2 tags) select plan_flac_tags over the same make_tag_edits (with a Vorbis comment: "AG4TEST";
//      the additions of bits 3, 4, 5 and 7 become one new Vorbis comment) instead of plan_flac_save;
//      the same bits of a WAV input (also behind ID3v2 tags) select plan_wav_tags over make_tag_edits (an INFO item is "AG4T"; the additions of bits 3, 4,
//      5 and 7 become one: a new INFO list when the model has none, else a new `id3 ` chunk) instead of plan_wav_save;
//      the same bits of an AIFF or AIFF-C input (also behind ID3v2 tags) select plan_aiff_tags over make_tag_edits (an item is "ANNO" in a run of text
//      chunks; the additions of bits 3, 4, 5 and 7 become one: a new run when the model has none, else a new `ID3 ` chunk) with the fixed time stamp of
//      1970-01-01 (0x7C25B080) for a new comment, instead of plan_aiff_save; on the four per-tag routes a Failure with AG4_INTERNAL is a finding (step 5,
//      P18; before it only on the AIFF route), and so it is on the four field routes (step 6: they go through the resolver);
//      every regression input found before has one of them set and so keeps its route (no AIFF input among them had them clear: none is taken over by
//      the AIFF route)
//      bits 2-3 of byte 5 both set with bit 7 of byte 2 and bit 6 of byte 3 clear (three committed inputs have it set): the general fields by random lists (set_random_rules, plan_by_rules), in every format
//   6-7: the call to fault (0 or the call count + 1: none)
// A Failure at any step is allowed; anything else is a finding.  After a fault the file is the original byte for byte, no other file is left;
// without a failure it is the plan applied to the original byte for byte, with every audio byte copied, and a file that parses; at Verify Full the reader
// also finds the same audio in it; the fault-free run fails only with a limit, a refusal
// (Unsupported) or a failed verification (the written file is read differently), and then the file is the original.
inline void fuzz_write(Bytes in) {
    constexpr size_t kControl = 8;
    if (in.size() <= kControl) return;
    const auto c = [&](size_t i) { return static_cast<uint8_t>(in[i]); };
    const std::vector<std::byte> original(in.begin() + kControl, in.end());
    const size_t form_at = behind_id3v2(original);
    const auto starts = [&](const char* tag) { return original.size() >= form_at + 12 && std::memcmp(original.data() + form_at, tag, 4) == 0; };
    // a FLAC stream, behind ID3v2 tags or not (the tags around a stream are changed per tag)
    const bool is_flac = original.size() >= form_at + 4 && std::memcmp(original.data() + form_at, "fLaC", 4) == 0;
    const bool is_wav = starts("RIFF") || starts("RIFX") || starts("RF64") || starts("BW64");
    const bool is_aiff = starts("FORM");
    const bool is_ape = starts("MAC "), is_wavpack = starts("wvpk");
    const bool is_ape_audio = is_ape || is_wavpack;
    const bool is_mp4 = original.size() >= form_at + 8 && (std::memcmp(original.data() + form_at + 4, "ftyp", 4) == 0 || std::memcmp(original.data() + form_at + 4, "moov", 4) == 0);
    const bool is_ogg = !is_mp4 && original.size() >= form_at + 4 && std::memcmp(original.data() + form_at, "OggS", 4) == 0;
    const bool is_asf = !is_mp4 && !is_ogg && original.size() >= form_at + 16 && std::equal(ag4::asf_id::kHeader.begin(), ag4::asf_id::kHeader.end(), original.begin() + static_cast<std::ptrdiff_t>(form_at));
    const bool is_tta = !is_mp4 && !is_ogg && !is_asf && starts("TTA1");
    const bool is_musepack = !is_mp4 && !is_ogg && !is_asf && (starts("MPCK") || (original.size() >= form_at + 12 && std::memcmp(original.data() + form_at, "MP+", 3) == 0 && (static_cast<uint8_t>(original[form_at + 3]) & 0x0F) == 7));
    const bool is_aac = !is_mp4 && !is_ogg && !is_asf && !is_tta && !is_musepack && raw_aac_begins(original);
    const char* extension = is_asf ? "wma" : is_mp4 ? "m4a" : is_ogg ? "ogg" : is_flac ? "flac" : is_wav ? "wav" : is_aiff ? "aiff" : is_ape ? "ape" : is_wavpack ? "wv" : is_tta ? "tta" : is_musepack ? "mpc" : is_aac ? "aac" : "mp3";

    ag4::EditSet edits;
    static const size_t lengths[] = {1, 40, 300, 5000};
    const auto long_text = [&](char fill) { return std::string(lengths[c(1) & 3], fill); };
    if (c(0) & 0x01) edits.set(ag4::Field::Title, "Title");
    if (c(0) & 0x02) edits.set(ag4::Field::Artist, long_text('a'));
    if (c(0) & 0x04) edits.set(ag4::Field::Comment, "caf\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x98\x80");
    if (c(0) & 0x08) edits.remove(ag4::Field::Album);
    if (c(0) & 0x10) edits.set(ag4::Field::Track, "7/12");
    if (c(0) & 0x20) edits.remove(ag4::Field::Title);
    if (c(0) & 0x40) edits.set(ag4::Field::Lyrics, long_text('l'));
    if (c(0) & 0x80) edits.set(ag4::Field::Year, "2026");
    add_rating_edits(edits, c(0));
    if (edits.empty()) edits.set(ag4::Field::Title, "Title");

    const int64_t version = (c(2) & 1) ? 4 : 3;
    const int64_t encoding = version == 3 ? 1 + ((c(2) >> 1) & 3) % 3 : 1 + ((c(2) >> 1) & 3);
    static const int64_t max_padding[] = {0, 64, 1024, 65536};
    ag4::ConfigValues config;
    try {
        config.assign_int(AG4_OPT_ID3V2_VERSION, version);
        config.assign_int(AG4_OPT_ID3V2_ENCODING, encoding);
        config.assign_int(AG4_OPT_WRITE, 1 + (c(3) & 3) % 3);
        config.assign_int(AG4_OPT_SECONDARY_TAGS, 1 + ((c(3) >> 2) & 3) % 3);
        config.assign_int(AG4_OPT_VERIFY, 1 + ((c(3) >> 4) & 1));
        config.assign_int(AG4_OPT_SYNC_TO_DISK, (c(3) >> 5) & 1);
        // every padding stays within the maximum: a default above it made the configuration invalid, and no input ran with a maximum below 4096 (found 2026-12-25)
        const int64_t most = max_padding[c(5) & 3], padding = std::min(static_cast<int64_t>(c(4)) * 16, most);
        for (const int32_t option : {AG4_OPT_PADDING_ID3V2, AG4_OPT_PADDING_FLAC, AG4_OPT_PADDING_RIFF, AG4_OPT_PADDING_MP4}) config.assign_int(option, padding);
        config.assign_int(AG4_OPT_PADDING_OPUS_TAGS, 0);
        config.assign_int(AG4_OPT_PADDING_ASF, is_asf ? padding : 0);
        config.assign_int(AG4_OPT_MAX_PADDING, most);
        config.validate();
    } catch (const ag4::Failure&) {
        return;
    }

    ag4::WritePlan plan;
    ag4::AudioRanges exact;
    std::vector<std::byte> original_audio;
    ag4::FileModel model;
    try {
        const ag4::MemorySource src{std::span<const std::byte>(original)};
        model = ag4::read_model(src, extension, config, false);
        if (is_mp4) {
            if (model.format.container != ag4::Container::Mp4) return;
        } else if (is_ogg) {
            if (model.format.container != ag4::Container::Ogg) return;
        } else if (is_asf) {
            if (model.format.container != ag4::Container::Asf) return;
        } else if (is_wav) {
            const ag4::Container k = model.format.container;
            if (k != ag4::Container::Wav && k != ag4::Container::Rifx && k != ag4::Container::Rf64 && k != ag4::Container::Bw64) return;
        } else if (is_aiff) {
            if (model.format.container != ag4::Container::Aiff) return;
        } else if (is_ape_audio) {
            if (!ag4::is_ape_audio(model.format.container)) return;
        } else if (is_tta) {
            if (model.format.container != ag4::Container::Tta) return;
        } else if (is_musepack) {
            if (model.format.container != ag4::Container::Musepack) return;
        } else if (is_aac) {
            if (!ag4::is_aac(model.format.container)) return;
        } else if (model.format.container != (is_flac ? ag4::Container::Flac : ag4::Container::MpegAudio)) {
            return;
        }
        exact = ag4::compute_exact_audio_ranges(src, model, config.limits());
        if (is_mp4 && exact.ranges.empty()) exact = ag4::ranges_to_protect(src, model, config.limits());   // as the save does (O2)
        if ((c(2) & 0x80) != 0 && (c(3) & 0x40) == 0 && (c(5) & 0x0C) == 0x0C) {
            // the general fields by the rules: lists from bytes 1, 4 and 0, beside a call per tag on the first tag (bit 6 of byte 2)
            set_random_rules(config, model.format.container, static_cast<uint32_t>(c(1)) | static_cast<uint32_t>(c(4)) << 8 | static_cast<uint32_t>(c(0) & 1) << 16);
            ag4::TagEdits set;
            const bool read_only = !model.tags.empty() && (model.tags.front().type == ag4::TagType::MusepackChapters || model.tags.front().type == ag4::TagType::MusepackGain);
            if ((c(2) & 0x40) && !model.tags.empty() && !read_only) set.remove_tag(model.tags.front().id);
            for (const ag4::FieldEdit& e : edits.edits()) {
                if (e.value) set.set_field(e.field, *e.value);
                else set.remove_field(e.field);
            }
            set_random_maps(config, model.format.container, set, static_cast<uint32_t>(c(1)) << 8 | static_cast<uint32_t>(c(4)) | static_cast<uint32_t>(c(0)) << 16);
            try {
                config.validate();   // as the call that takes the rules does: a tag in the Write list of a field and in Remove
                plan = ag4::written_by_rules(model.format.container, config, set) ? ag4::plan_by_rules(model, src, set, config, 0x7C25B080u) : ag4::WritePlan();
                if (plan.steps.empty()) return;
                if (is_mp4) ag4::refuse_changed_audio(plan, exact);
            } catch (const ag4::Failure& f) {
                if (f.status() == AG4_INTERNAL) throw std::logic_error(std::string("plan_by_rules answered Internal: ") + f.what());
                throw;
            }
        } else if ((c(5) & 0x0C) == 0 || is_aac || is_tta || is_musepack || is_mp4 || is_ogg || is_asf) {
            // writing per tag: make_tag_edits builds only calls the C API accepts, so no planner answers Internal (step 5 P18: on every per-tag route; before it,
            // only on the AIFF route)
            // a FLAC, MPEG audio, WAV or AIFF input with bits 3-4 of byte 2 not both clear: the mixed route (field calls beside the calls per tag, make_mixed_flac_edits)
            const bool is_mpeg = !is_flac && !is_wav && !is_aiff && !is_ape_audio && !is_aac && !is_tta && !is_musepack && !is_mp4 && !is_ogg && !is_asf;
            const bool mixed = ((is_flac || is_wav || is_aiff || is_ape_audio) && (c(2) & 0x18) != 0) || (is_mpeg && (c(2) & 0x18) != 0 && (c(2) & 0x38) != 0x38);
            ag4::FileModel around;   // of an ASF file the tags around the objects alone: the others have their own calls; of a Musepack file those that are written
            if (is_asf) {
                around = model;
                std::erase_if(around.tags, [](const ag4::TagInstance& t) { return ag4::asf_attribute_object(t.type).has_value(); });
            }
            if (is_musepack) {
                around = model;
                std::erase_if(around.tags, [](const ag4::TagInstance& t) { return t.type == ag4::TagType::MusepackChapters || t.type == ag4::TagType::MusepackGain; });
            }
            const ag4::FileModel& shared = is_asf || is_musepack ? around : model;
            ag4::TagEdits tag_edits = mixed ? make_mixed_flac_edits(model, c(0), c(1), c(2)) : is_asf && (c(2) & 0x20) ? ag4::TagEdits() : make_tag_edits(shared, c(0), c(1), c(2));
            if (c(3) & 0x80) {
                if (is_flac || is_wav || is_aiff) add_new_outer_tags(model, tag_edits, static_cast<uint8_t>(c(1) >> 2), (c(2) & 0x40) != 0);
                else if (!(is_mp4 || is_ogg || is_asf) || (c(2) & 0x20)) add_new_ape1(model, tag_edits);
                if (is_mp4) add_new_ilst(model, tag_edits, (c(2) & 0x20) == 0, (c(2) & 0x40) != 0);
                if (is_ogg) add_new_ogg_tags(model, tag_edits, static_cast<uint8_t>(c(1) >> 2));
            }
            if (is_mp4 && (c(2) & 0x10)) add_new_mp4_tags(model, src, config, tag_edits, static_cast<uint8_t>(c(1) >> 2), (c(2) & 0x40) != 0);
            if (is_asf) add_asf_changes(model, src, config.limits(), tag_edits, static_cast<uint32_t>(c(1)) | static_cast<uint32_t>(c(4)) << 8 | static_cast<uint32_t>(c(0)) << 16);
            if (c(3) & 0x40) add_caller_decides(shared, tag_edits, static_cast<uint8_t>(c(1) >> 2), (c(1) & 1) != 0, is_mp4 && (c(2) & 0x18) != 0);
            const char* planner = is_asf ? "plan_asf_tags" : is_mp4 ? "plan_mp4_tags" : is_ogg ? "plan_ogg_tags" : is_aiff ? "plan_aiff_tags" : is_flac ? "plan_flac_tags" : is_wav ? "plan_wav_tags" : is_ape_audio ? "plan_ape_audio_tags" : is_aac ? "plan_aac_tags" : is_tta ? "plan_tta_tags" : is_musepack ? "plan_musepack_tags" : "plan_mpeg_tags";
            try {
                plan = is_mp4  ? ag4::plan_mp4_tags(model, src, tag_edits, config)
                     : is_ogg  ? ag4::plan_ogg_tags(model, src, tag_edits, config)
                     : is_asf  ? ag4::plan_asf_tags(model, src, tag_edits, config)
                     : is_aiff ? ag4::plan_aiff_tags(model, src, tag_edits, config, 0x7C25B080u)
                     : is_flac ? ag4::plan_flac_tags(model, src, tag_edits, config)
                     : is_wav  ? ag4::plan_wav_tags(model, src, tag_edits, config)
                     : is_ape_audio ? ag4::plan_ape_audio_tags(model, src, tag_edits, config)
                     : is_aac  ? ag4::plan_aac_tags(model, src, tag_edits, config)
                     : is_tta  ? ag4::plan_tta_tags(model, src, tag_edits, config)
                     : is_musepack ? ag4::plan_musepack_tags(model, src, tag_edits, config)
                               : ag4::plan_mpeg_tags(model, src, tag_edits, config);
                if (is_mp4) ag4::refuse_changed_audio(plan, exact);   // as the save does
            } catch (const ag4::Failure& f) {
                if (f.status() == AG4_INTERNAL) throw std::logic_error(std::string(planner) + " answered Internal for changes the API can make: " + f.what());
                throw;
            }
        } else {
            // step 6: the general fields go through the resolver and the planner per tag, so a Failure with AG4_INTERNAL is a finding here too
            const char* planner = is_flac ? "plan_flac_save" : is_wav ? "plan_wav_save" : is_aiff ? "plan_aiff_save" : is_ape_audio ? "plan_ape_audio_save" : "plan_mpeg_save";
            try {
                plan = is_flac ? ag4::plan_flac_save(model, src, edits, config)
                     : is_wav  ? ag4::plan_wav_save(model, src, edits, config)
                     : is_aiff ? ag4::plan_aiff_save(model, src, edits, config)
                     : is_ape_audio ? ag4::plan_ape_audio_save(model, src, edits, config)
                               : ag4::plan_mpeg_save(model, src, edits, config);
            } catch (const ag4::Failure& f) {
                if (f.status() == AG4_INTERNAL) throw std::logic_error(std::string(planner) + " answered Internal on the field route: " + f.what());
                throw;
            }
        }
        original_audio = audio_bytes_of(original, extension);
    } catch (const ag4::Failure&) {
        return;
    }

    const ag4::Path dir = "/d";
    const std::string file_name = std::string("song.") + extension;
    const ag4::Path file = "/d/" + file_name;
    ag4::SimFs initial;
    initial.mkdir(dir);
    initial.put_file(file, original);
    ag4::Identity recorded;
    {
        ag4::SimFs probe(initial);
        const auto src = probe.open_read(file);
        recorded = ag4::record_identity(*src, *src->opened_stat());
    }

    // true if the executor failed (with a Failure)
    std::string message;
    const auto describe = [&] {
        std::string d = "size " + std::to_string(original.size()) + ", audio";
        for (const ag4::ByteRange& r : exact.ranges) d += " [" + std::to_string(r.offset) + "+" + std::to_string(r.length) + "]";
        d += "; tags";
        for (const ag4::TagInstance& t : model.tags) d += " " + std::to_string(static_cast<int>(t.type)) + "@[" + std::to_string(t.range.offset) + "+" + std::to_string(t.range.length) + "]";
        d += "; steps";
        for (const ag4::Step& st : plan.steps)
            d += std::string(" ") + (st.kind == ag4::StepKind::Copy ? "Copy" : st.kind == ag4::StepKind::Emit ? "Emit" : "Removed") + "[" +
                 std::to_string(st.source.offset) + "+" + std::to_string(st.source.length) + "," + std::to_string(st.bytes.size()) + "]";
        return d;
    };
    const auto run = [&](ag4::SimFs& fs, const ag4::Plan& fault, uint64_t* calls, bool* fired, ag4_status* status) {
        ag4::InjectingVfs injecting(fs, fault);
        ag4::ExecutorOptions options;
        options.tokens = [] { return std::string("0000000000000001"); };
        ag4::CallContext context(nullptr);
        ag4::FileModel model_out;
        ag4::Identity identity_out;
        bool failed = false;
        try {
            (void)ag4::execute_save(injecting, file, recorded, model, exact, plan, config, context, model_out, identity_out, options);
        } catch (const ag4::Failure& f) {
            failed = true;
            *status = f.status();
            message = f.what();
        }
        *calls = injecting.calls();
        *fired = injecting.fired();
        return failed;
    };

    uint64_t calls = 0;
    bool fired = false;
    ag4_status status = AG4_OK;
    {
        ag4::SimFs fs(initial);
        const bool failed = run(fs, ag4::Plan{}, &calls, &fired, &status);
        // A refusal is fine; so is a failed verification, if the save found out before it replaced anything: a file with junk among its frames or a few
        // frames behind a tag that grew is read differently once the tag has another size (found four times by this target), and the verifier then
        // refuses to prove the audio.  A writer that refuses valid files is caught by the roundtrip over real files, not here.  Either way nothing may change.
        const bool not_recognised = status == AG4_VERIFICATION_FAILED;
        if (failed && status != AG4_LIMIT_EXCEEDED && status != AG4_UNSUPPORTED && !not_recognised)
            throw std::logic_error("the fault-free save failed with " + std::to_string(status) + ": " + message + "; " + describe());
        if (failed) {
            require(fs.contents(file) == original, "the refused save changed the file");
            require(fs.list(dir).size() == 1, "the refused save left a file behind");
            return;
        }
    }

    const std::vector<ag4::FaultSpec> specs = ag4::default_fault_specs();
    const uint64_t at = (static_cast<uint64_t>(c(6)) | static_cast<uint64_t>(c(7)) << 8) % (calls + 1);   // 0: no fault
    const ag4::FaultSpec spec = specs[(c(5) >> 4) % specs.size()];
    ag4::SimFs fs(initial);
    const bool failed = run(fs, ag4::Plan{at, spec.kind, spec.status}, &calls, &fired, &status);

    const std::vector<std::string> names = fs.list(dir);
    require(names.size() == 1 && names[0] == file_name, "a file is left behind besides the target");
    const std::vector<std::byte> content = fs.contents(file);
    if (failed) {
        require(content == original, "the save failed but the file is not the original");
        return;
    }
    require_saved_as_planned(original, content, plan, exact.ranges);
    // What the reader then finds is promised only by Verify Full; Verify Structure promises a file that parses, the audio's start and that it ends inside the limit.
    const bool full = config.get_enum<ag4::VerifyLevel>(AG4_OPT_VERIFY) != ag4::VerifyLevel::Structure;
    bool parses = true;
    std::vector<std::byte> audio;
    try {
        if (full) {
            audio = audio_bytes_of(content, extension);
        } else {
            const ag4::MemorySource src{std::span<const std::byte>(content)};
            (void)ag4::read_model(src, extension, config, false);
        }
    } catch (const ag4::Failure&) {
        parses = false;
    }
    require(parses, "the saved file does not parse");
    if (full) require(audio == original_audio, "the saved file has other audio");
}

}  // namespace ag4fuzz
