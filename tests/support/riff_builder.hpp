// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Builds synthetic RIFF/WAVE, RIFX, RF64, BW64, AIFF and AIFF-C files for the tests.  Every byte layout here is written from the published
// documents (IBM/Microsoft RIFF 1991, the 1994 update, mmreg.h, EBU Tech 3285 and 3306, ITU-R BS.2088, AES46, Apple AIFF 1.3 and AIFF-C 1991),
// never from src/, and the builder is checked against FFmpeg's ffprobe (tools/check/riff_reference.py --selftest), so that "a valid file" is not
// defined by the library alone (lesson L10).

#include "io/source.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace testsupport::riffb {

using Bytes = std::vector<std::byte>;

enum class Form { Riff, Rifx, Rf64, Bw64, Aiff, Aifc };

// declared_size: a size field that differs from the payload on purpose (the pad byte follows the real payload).
struct Chunk {
    std::string id;
    Bytes payload;
    std::optional<uint64_t> declared_size;
};

struct BextSpec {
    std::string description;
    std::string originator;
    std::string originator_reference;
    std::string origination_date = "2026:10:10";   // yyyy:mm:dd
    std::string origination_time = "12:00:00";     // hh:mm:ss
    uint64_t time_reference = 0;
    uint16_t version = 2;
    std::array<uint8_t, 64> umid{};
    int16_t loudness_value = 0;
    int16_t loudness_range = 0;
    int16_t max_true_peak = 0;
    int16_t max_momentary = 0;
    int16_t max_short_term = 0;
    std::string coding_history;
};

struct CartSpec {
    std::string version = "0101";
    std::string title, artist, cut_id, client_id, category, classification, out_cue;
    std::string start_date, start_time, end_date, end_time;   // "yyyy/mm/dd", "hh:mm:ss"
    std::string producer_app_id, producer_app_version, user_def;
    uint32_t level_reference = 0;
    std::array<std::pair<std::string, uint32_t>, 8> post_timer{};   // FOURCC usage + value
    std::string url;
    std::string tag_text;
};

struct CommentSpec {
    uint32_t time_stamp = 0;
    uint16_t marker_id = 0;
    std::string text;
};

namespace detail {

inline void put_le(Bytes& b, uint64_t v, int n) {
    for (int i = 0; i < n; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}
inline void put_be(Bytes& b, uint64_t v, int n) {
    for (int i = n - 1; i >= 0; --i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}
inline void put(Bytes& b, uint64_t v, int n, bool big_endian) {
    if (big_endian)
        put_be(b, v, n);
    else
        put_le(b, v, n);
}
inline void put_text(Bytes& b, std::string_view s) {
    for (char c : s) b.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
}
// A fixed-length ASCII field: the text, then NULs up to `n` (the text is cut when longer).
inline void put_field(Bytes& b, std::string_view s, size_t n) {
    for (size_t i = 0; i < n; ++i) b.push_back(i < s.size() ? static_cast<std::byte>(static_cast<unsigned char>(s[i])) : std::byte{0});
}
inline void append(Bytes& to, const Bytes& from) { to.insert(to.end(), from.begin(), from.end()); }

inline bool big_endian_form(Form f) { return f == Form::Rifx || f == Form::Aiff || f == Form::Aifc; }

// A chunk as it lies in the file: ID, size, payload, and a pad byte behind an odd payload (RIFF 1991: "word-aligned"; EA IFF 85: the same).
inline Bytes chunk_bytes(const Chunk& c, bool big_endian) {
    Bytes out;
    put_text(out, c.id.substr(0, 4));
    for (size_t i = c.id.size(); i < 4; ++i) out.push_back(std::byte{' '});
    put(out, c.declared_size ? *c.declared_size : c.payload.size(), 4, big_endian);
    append(out, c.payload);
    if (c.payload.size() % 2 != 0) out.push_back(std::byte{0});
    return out;
}

}  // namespace detail

// The whole file: header, chunks with pad bytes.  The form size counts the 4-byte form type and the chunks including their pad bytes.
// RF64 and BW64 get 0xFFFFFFFF as their size (their ds64 chunk is one of `chunks`).
inline Bytes file(Form form, const std::vector<Chunk>& chunks, std::optional<uint32_t> declared_form_size = {}) {
    const bool be = detail::big_endian_form(form);
    Bytes body;
    for (const Chunk& c : chunks) detail::append(body, detail::chunk_bytes(c, be));
    Bytes out;
    switch (form) {
        case Form::Riff: detail::put_text(out, "RIFF"); break;
        case Form::Rifx: detail::put_text(out, "RIFX"); break;
        case Form::Rf64: detail::put_text(out, "RF64"); break;
        case Form::Bw64: detail::put_text(out, "BW64"); break;
        case Form::Aiff:
        case Form::Aifc: detail::put_text(out, "FORM"); break;
    }
    const uint32_t real_size = static_cast<uint32_t>(4 + body.size());
    const uint32_t size = declared_form_size ? *declared_form_size : ((form == Form::Rf64 || form == Form::Bw64) ? 0xFFFFFFFFu : real_size);
    detail::put(out, size, 4, be);
    switch (form) {
        case Form::Aiff: detail::put_text(out, "AIFF"); break;
        case Form::Aifc: detail::put_text(out, "AIFC"); break;
        default: detail::put_text(out, "WAVE"); break;
    }
    detail::append(out, body);
    return out;
}

// A LIST chunk: the list type and the subchunks (each with its pad byte), e.g. INFO, wavl, adtl.
inline Chunk list(std::string type, const std::vector<Chunk>& children, bool big_endian = false) {
    Chunk c{"LIST", {}, {}};
    detail::put_text(c.payload, type);
    for (const Chunk& child : children) detail::append(c.payload, detail::chunk_bytes(child, big_endian));
    return c;
}

// ---- the WAVE format chunk

// PCM-style 16-byte fmt: wFormatTag, nChannels, nSamplesPerSec, nAvgBytesPerSec, nBlockAlign, wBitsPerSample.
inline Chunk fmt_pcm(uint16_t channels, uint32_t rate, uint16_t bits, uint16_t format_tag = 1, bool big_endian = false) {
    const uint32_t bytes_per_sample = (bits + 7u) / 8u;
    const uint32_t block_align = channels * bytes_per_sample;
    Chunk c{"fmt ", {}, {}};
    detail::put(c.payload, format_tag, 2, big_endian);
    detail::put(c.payload, channels, 2, big_endian);
    detail::put(c.payload, rate, 4, big_endian);
    detail::put(c.payload, static_cast<uint64_t>(rate) * block_align, 4, big_endian);
    detail::put(c.payload, block_align, 2, big_endian);
    detail::put(c.payload, bits, 2, big_endian);
    return c;
}

// WAVEFORMATEX: the 16 bytes, cbSize, and `extra` (cbSize = extra.size()).
inline Chunk fmt_ex(uint16_t tag, uint16_t channels, uint32_t rate, uint32_t avg_bytes, uint16_t block_align, uint16_t bits, const Bytes& extra) {
    Chunk c{"fmt ", {}, {}};
    detail::put_le(c.payload, tag, 2);
    detail::put_le(c.payload, channels, 2);
    detail::put_le(c.payload, rate, 4);
    detail::put_le(c.payload, avg_bytes, 4);
    detail::put_le(c.payload, block_align, 2);
    detail::put_le(c.payload, bits, 2);
    detail::put_le(c.payload, extra.size(), 2);
    detail::append(c.payload, extra);
    return c;
}

// The sub-format GUID of the KSDATAFORMAT_SUBTYPE_* family for a format tag: {tag-0000-0010-8000-00AA00389B71} in file order
// (Data1 DWORD, Data2 WORD, Data3 WORD little endian, then the 8 bytes of Data4).
inline std::array<uint8_t, 16> ks_subformat(uint16_t tag) {
    return {static_cast<uint8_t>(tag & 0xFF), static_cast<uint8_t>(tag >> 8), 0, 0, 0x00, 0x00, 0x10, 0x00,
            0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
}

// WAVEFORMATEXTENSIBLE: format tag 0xFFFE, cbSize 22, wValidBitsPerSample, dwChannelMask, SubFormat.  `bits` is the container size.
inline Chunk fmt_extensible(uint16_t channels, uint32_t rate, uint16_t bits, uint16_t valid_bits, uint32_t channel_mask,
                            const std::array<uint8_t, 16>& sub_format) {
    Bytes extra;
    detail::put_le(extra, valid_bits, 2);
    detail::put_le(extra, channel_mask, 4);
    for (uint8_t b : sub_format) extra.push_back(static_cast<std::byte>(b));
    const uint32_t block_align = channels * ((bits + 7u) / 8u);
    return fmt_ex(0xFFFE, channels, rate, rate * block_align, static_cast<uint16_t>(block_align), bits, extra);
}

// MPEG1WAVEFORMAT (WAVE_FORMAT_MPEG 0x0050): WAVEFORMATEX with cbSize 22, then fwHeadLayer, dwHeadBitrate, fwHeadMode, fwHeadModeExt,
// wHeadEmphasis, fwHeadFlags, dwPTSLow, dwPTSHigh (40 bytes).  head_layer: ACM_MPEG_LAYER1 = 1, LAYER2 = 2, LAYER3 = 4.
inline Chunk fmt_mpeg1(uint16_t channels, uint32_t rate, uint32_t avg_bytes, uint16_t head_layer) {
    Bytes extra;
    detail::put_le(extra, head_layer, 2);
    detail::put_le(extra, static_cast<uint64_t>(avg_bytes) * 8, 4);                 // dwHeadBitrate in bit/s
    detail::put_le(extra, channels == 1 ? 8 : 1, 2);                               // ACM_MPEG_SINGLECHANNEL 8, ACM_MPEG_STEREO 1
    detail::put_le(extra, 0, 2);                                                   // fwHeadModeExt
    detail::put_le(extra, 1, 2);                                                   // wHeadEmphasis: none
    detail::put_le(extra, 0x10, 2);                                                // fwHeadFlags: ACM_MPEG_ID_MPEG1
    detail::put_le(extra, 0, 4);
    detail::put_le(extra, 0, 4);
    return fmt_ex(0x0050, channels, rate, avg_bytes, 1, 0, extra);
}

// MPEGLAYER3WAVEFORMAT (mmreg.h, 30 bytes): WAVEFORMATEX (tag 0x0055, 0 bits, cbSize 12), wID 1, fdwFlags, nBlockSize, nFramesPerBlock 1,
// nCodecDelay.
inline Chunk fmt_mpeg3(uint16_t channels, uint32_t rate, uint32_t avg_bytes) {
    Bytes extra;
    detail::put_le(extra, 1, 2);                                                   // wID: MPEGLAYER3_ID_MPEG
    detail::put_le(extra, 2, 4);                                                   // fdwFlags: MPEGLAYER3_FLAG_PADDING_OFF
    detail::put_le(extra, static_cast<uint64_t>(avg_bytes) * 8 * 144 / rate, 2);   // nBlockSize: bytes of a frame
    detail::put_le(extra, 1, 2);                                                   // nFramesPerBlock
    detail::put_le(extra, 0, 2);                                                   // nCodecDelay
    return fmt_ex(0x0055, channels, rate, avg_bytes, 1, 0, extra);
}

inline Chunk fact(uint32_t samples) {
    Chunk c{"fact", {}, {}};
    detail::put_le(c.payload, samples, 4);
    return c;
}

// ds64 (EBU Tech 3306 and ITU-R BS.2088): riffSize, dataSize, sampleCount (RF64) or dummy (BW64), each 64 bits low then high, tableLength,
// then the table of ChunkSize64 (FOURCC, low, high).
inline Chunk ds64(uint64_t form_size, uint64_t data_size, uint64_t sample_count, const std::vector<std::pair<std::string, uint64_t>>& table = {}) {
    Chunk c{"ds64", {}, {}};
    detail::put_le(c.payload, form_size, 8);
    detail::put_le(c.payload, data_size, 8);
    detail::put_le(c.payload, sample_count, 8);
    detail::put_le(c.payload, table.size(), 4);
    for (const auto& [id, size] : table) {
        detail::put_text(c.payload, id);
        detail::put_le(c.payload, size, 8);
    }
    return c;
}

inline Chunk data(Bytes payload) { return Chunk{"data", std::move(payload), {}}; }

// slnt (silence in a wavl list): a DWORD count of silent samples, no bytes.
inline Chunk slnt(uint32_t samples) {
    Chunk c{"slnt", {}, {}};
    detail::put_le(c.payload, samples, 4);
    return c;
}

// An INFO subchunk: a NUL-terminated string.
inline Chunk zstr(std::string id, std::string_view bytes) {
    Chunk c{std::move(id), {}, {}};
    detail::put_text(c.payload, bytes);
    c.payload.push_back(std::byte{0});
    return c;
}

// CSET: wCodePage, wCountryCode, wLanguageCode, wDialect.
inline Chunk cset(uint16_t code_page, uint16_t country = 0, uint16_t language = 0, uint16_t dialect = 0) {
    Chunk c{"CSET", {}, {}};
    detail::put_le(c.payload, code_page, 2);
    detail::put_le(c.payload, country, 2);
    detail::put_le(c.payload, language, 2);
    detail::put_le(c.payload, dialect, 2);
    return c;
}

// bext (EBU Tech 3285 v2): Description 256, Originator 32, OriginatorReference 32, OriginationDate 10, OriginationTime 8, TimeReference
// (two DWORDs), Version, UMID 64, five loudness WORDs, 180 reserved bytes, CodingHistory (the rest).
inline Chunk bext(const BextSpec& s) {
    Chunk c{"bext", {}, {}};
    Bytes& p = c.payload;
    detail::put_field(p, s.description, 256);
    detail::put_field(p, s.originator, 32);
    detail::put_field(p, s.originator_reference, 32);
    detail::put_field(p, s.origination_date, 10);
    detail::put_field(p, s.origination_time, 8);
    detail::put_le(p, s.time_reference & 0xFFFFFFFFu, 4);
    detail::put_le(p, s.time_reference >> 32, 4);
    detail::put_le(p, s.version, 2);
    for (uint8_t b : s.umid) p.push_back(static_cast<std::byte>(b));
    detail::put_le(p, static_cast<uint16_t>(s.loudness_value), 2);
    detail::put_le(p, static_cast<uint16_t>(s.loudness_range), 2);
    detail::put_le(p, static_cast<uint16_t>(s.max_true_peak), 2);
    detail::put_le(p, static_cast<uint16_t>(s.max_momentary), 2);
    detail::put_le(p, static_cast<uint16_t>(s.max_short_term), 2);
    detail::put_field(p, "", 180);
    detail::put_text(p, s.coding_history);
    return c;
}

// cart (AES46-2002): Version 4, Title..OutCue 7 x 64, StartDate 10, StartTime 8, EndDate 10, EndTime 8, ProducerAppID, ProducerAppVersion,
// UserDef 3 x 64, LevelReference DWORD, PostTimer 8 x (FOURCC + DWORD), Reserved 276, URL 1024, TagText (the rest).
inline Chunk cart(const CartSpec& s) {
    Chunk c{"cart", {}, {}};
    Bytes& p = c.payload;
    detail::put_field(p, s.version, 4);
    for (const std::string* f : {&s.title, &s.artist, &s.cut_id, &s.client_id, &s.category, &s.classification, &s.out_cue}) detail::put_field(p, *f, 64);
    detail::put_field(p, s.start_date, 10);
    detail::put_field(p, s.start_time, 8);
    detail::put_field(p, s.end_date, 10);
    detail::put_field(p, s.end_time, 8);
    for (const std::string* f : {&s.producer_app_id, &s.producer_app_version, &s.user_def}) detail::put_field(p, *f, 64);
    detail::put_le(p, s.level_reference, 4);
    for (const auto& [usage, value] : s.post_timer) {
        detail::put_field(p, usage, 4);
        detail::put_le(p, value, 4);
    }
    detail::put_field(p, "", 276);
    detail::put_field(p, s.url, 1024);
    detail::put_text(p, s.tag_text);
    return c;
}

// DISP: a DWORD clipboard format (CF_TEXT 1, CF_DIB 8), then the data.
inline Chunk disp(uint32_t type, Bytes data_bytes) {
    Chunk c{"DISP", {}, {}};
    detail::put_le(c.payload, type, 4);
    detail::append(c.payload, data_bytes);
    return c;
}

// The id3 chunk written by FFmpeg ('id3 ') or iTunes/foobar2000 ('ID3 '): an ID3v2 tag as the payload.
inline Chunk id3(const Bytes& id3v2_tag, bool upper_case = false) { return Chunk{upper_case ? "ID3 " : "id3 ", id3v2_tag, {}}; }

// ---- IEEE 754 80-bit extended (AIFF sample rate), big endian: sign 1 bit, exponent 15 bits biased 16383, 64-bit mantissa with an explicit
// integer bit.  A positive integer r = m * 2^e with the top bit of m at bit 63: exponent field = 16383 + (position of the top bit of r).
inline std::array<uint8_t, 10> ext80(uint32_t rate) {
    std::array<uint8_t, 10> out{};
    if (rate == 0) return out;
    int top = 31;
    while (((rate >> top) & 1u) == 0) --top;
    const uint16_t exponent = static_cast<uint16_t>(16383 + top);
    const uint64_t mantissa = static_cast<uint64_t>(rate) << (63 - top);
    out[0] = static_cast<uint8_t>(exponent >> 8);   // the sign bit is 0
    out[1] = static_cast<uint8_t>(exponent & 0xFF);
    for (int i = 0; i < 8; ++i) out[2 + i] = static_cast<uint8_t>((mantissa >> (56 - 8 * i)) & 0xFF);
    return out;
}

// ---- AIFF and AIFF-C chunks (all integers big endian)

// COMM of AIFF (18 bytes): numChannels, numSampleFrames, sampleSize, sampleRate (extended).
inline Chunk comm(uint16_t channels, uint32_t frames, uint16_t bits, uint32_t rate) {
    Chunk c{"COMM", {}, {}};
    detail::put_be(c.payload, channels, 2);
    detail::put_be(c.payload, frames, 4);
    detail::put_be(c.payload, bits, 2);
    for (uint8_t b : ext80(rate)) c.payload.push_back(static_cast<std::byte>(b));
    return c;
}

// COMM of AIFF-C: the 18 bytes, compressionType (FOURCC), compressionName (a pstring: count byte, the text, a pad byte so that the whole
// pstring has an even length).
inline Chunk comm_c(uint16_t channels, uint32_t frames, uint16_t bits, uint32_t rate, std::string type, std::string name) {
    Chunk c = comm(channels, frames, bits, rate);
    detail::put_text(c.payload, type.substr(0, 4));
    c.payload.push_back(static_cast<std::byte>(name.size()));
    detail::put_text(c.payload, name);
    if ((1 + name.size()) % 2 != 0) c.payload.push_back(std::byte{0});
    return c;
}

// FVER: the timestamp 0xA2805140 (AIFF-C version 1).
inline Chunk fver() {
    Chunk c{"FVER", {}, {}};
    detail::put_be(c.payload, 0xA2805140u, 4);
    return c;
}

// SSND: offset, blockSize, then `offset` bytes that are not sample frames, then the sound data.
inline Chunk ssnd(Bytes sound_data, uint32_t offset = 0, uint32_t block_size = 0) {
    Chunk c{"SSND", {}, {}};
    c.payload.reserve(8 + static_cast<size_t>(offset) + sound_data.size());   // also keeps GCC 15 -O3 from a false -Warray-bounds
    detail::put_be(c.payload, offset, 4);
    detail::put_be(c.payload, block_size, 4);
    c.payload.insert(c.payload.end(), offset, std::byte{0});
    detail::append(c.payload, sound_data);
    return c;
}

// NAME, AUTH, "(c) ", ANNO: the text, not NUL-terminated; the chunk size is its length.
inline Chunk text(std::string id, std::string value) {
    Chunk c{std::move(id), {}, {}};
    detail::put_text(c.payload, value);
    return c;
}

// COMT: numComments, then per comment timeStamp (ulong), marker (short), count (ushort), the text and a pad byte when the text is odd.
inline Chunk comt(const std::vector<CommentSpec>& comments) {
    Chunk c{"COMT", {}, {}};
    detail::put_be(c.payload, comments.size(), 2);
    for (const CommentSpec& m : comments) {
        detail::put_be(c.payload, m.time_stamp, 4);
        detail::put_be(c.payload, m.marker_id, 2);
        detail::put_be(c.payload, m.text.size(), 2);
        detail::put_text(c.payload, m.text);
        if (m.text.size() % 2 != 0) c.payload.push_back(std::byte{0});
    }
    return c;
}

// A deterministic ramp of `frames` sample frames.  8 bits: unsigned in RIFF/RIFX (`aiff` = true: signed, as AIFF defines it); 9 bits and
// more: signed, in the smallest whole number of bytes; little endian, or big endian for AIFF and RIFX.
inline Bytes pcm_payload(size_t frames, uint16_t channels, uint16_t bits, bool big_endian = false, bool aiff = false) {
    const int n = (bits + 7) / 8;
    const uint64_t range = n >= 8 ? ~0ull : (1ull << (8 * n));
    Bytes out;
    out.reserve(frames * channels * static_cast<size_t>(n));
    for (size_t i = 0; i < frames; ++i)
        for (uint16_t ch = 0; ch < channels; ++ch) {
            uint64_t v = (static_cast<uint64_t>(i) * 37u + static_cast<uint64_t>(ch) * 101u) % range;   // an unsigned ramp in the container
            if (n > 1 || aiff) v = (v + range / 2) % range;                                            // signed: the same ramp, shifted through zero
            detail::put(out, v, n, big_endian);
        }
    return out;
}

// A ByteSource of `size` bytes: the given byte strings at their offsets, zeros elsewhere (a 4 GiB RF64 file without 4 GiB of memory).
class SparseSource final : public ag4::ByteSource {
public:
    SparseSource(uint64_t size, std::vector<std::pair<uint64_t, Bytes>> pieces) : size_(size), pieces_(std::move(pieces)) {}
    uint64_t size() const override { return size_; }
    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
        if (offset >= size_) return 0;
        const size_t n = static_cast<size_t>(std::min<uint64_t>(dst.size(), size_ - offset));
        std::fill(dst.begin(), dst.begin() + static_cast<std::ptrdiff_t>(n), std::byte{0});
        for (const auto& [at, bytes] : pieces_) {
            const uint64_t lo = std::max<uint64_t>(at, offset);
            const uint64_t hi = std::min<uint64_t>(at + bytes.size(), offset + n);
            if (lo < hi) std::memcpy(dst.data() + (lo - offset), bytes.data() + (lo - at), static_cast<size_t>(hi - lo));
        }
        return n;
    }

private:
    uint64_t size_;
    std::vector<std::pair<uint64_t, Bytes>> pieces_;
};

}  // namespace testsupport::riffb
