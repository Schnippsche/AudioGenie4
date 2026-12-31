// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Builds synthetic ASF / WMA files for the tests.  Every byte layout here is written from the Microsoft ASF specification, revision 01.20.03
// (docs/formats/asf-sources.md, sections 2 to 6 and 9) and the Windows Media Format SDK pages named there, never from src/; the builder is
// checked against tools/check/asf_reference.py (an independent reader), ffprobe, FFmpeg and mutagen through tools/check/asf_reference.py
// --selftest, so that "a valid file" is not defined by the library alone (lesson L10).
//
// The media objects are pseudo-random bytes (the builder writes no real WMA bitstream; the container does not look into them).  They are packed
// into fixed-size data packets as the specification describes: one payload per packet or several, fragments of objects that do not fit,
// accurate or zero padding length, optional error correction data.

#include "io/source.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace testsupport::asfb {

using Bytes = std::vector<std::byte>;

namespace detail {

inline void put_le(Bytes& b, uint64_t v, int n) {
    for (int i = 0; i < n; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}
inline void append(Bytes& to, const Bytes& from) { to.insert(to.end(), from.begin(), from.end()); }
inline int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    throw std::invalid_argument("not a hexadecimal digit");
}

}  // namespace detail

// ---- GUIDs (specification 10; stored as a Windows GUID: Data1 to Data3 little endian, Data4 as written)

// "75B22630-668E-11CF-A6D9-00AA0062CE6C" -> the 16 bytes of the file.
inline Bytes guid(std::string_view text) {
    if (text.size() != 36) throw std::invalid_argument("a GUID text has 36 characters");
    Bytes hex;   // the 16 bytes in the order of the text
    for (size_t i = 0; i < text.size();) {
        if (text[i] == '-') {
            ++i;
            continue;
        }
        hex.push_back(static_cast<std::byte>(detail::hex_digit(text[i]) * 16 + detail::hex_digit(text[i + 1])));
        i += 2;
    }
    Bytes out(16);
    for (int i = 0; i < 4; ++i) out[i] = hex[3 - i];          // Data1
    for (int i = 0; i < 2; ++i) out[4 + i] = hex[5 - i];      // Data2
    for (int i = 0; i < 2; ++i) out[6 + i] = hex[7 - i];      // Data3
    for (int i = 8; i < 16; ++i) out[i] = hex[i];             // Data4
    return out;
}

namespace id {
inline constexpr const char* kHeader = "75B22630-668E-11CF-A6D9-00AA0062CE6C";
inline constexpr const char* kData = "75B22636-668E-11CF-A6D9-00AA0062CE6C";
inline constexpr const char* kSimpleIndex = "33000890-E5B1-11CF-89F4-00A0C90349CB";
inline constexpr const char* kFileProperties = "8CABDCA1-A947-11CF-8EE4-00C00C205365";
inline constexpr const char* kStreamProperties = "B7DC0791-A9B7-11CF-8EE6-00C00C205365";
inline constexpr const char* kHeaderExtension = "5FBF03B5-A92E-11CF-8EE3-00C00C205365";
inline constexpr const char* kCodecList = "86D15240-311D-11D0-A3A4-00A0C90348F6";
inline constexpr const char* kContentDescription = "75B22633-668E-11CF-A6D9-00AA0062CE6C";
inline constexpr const char* kExtendedContentDescription = "D2D0A440-E307-11D2-97F0-00A0C95EA850";
inline constexpr const char* kStreamBitrateProperties = "7BF875CE-468D-11D1-8D82-006097C9A2B2";
inline constexpr const char* kPadding = "1806D474-CADF-4509-A4BA-9AABCB96AAE8";
inline constexpr const char* kLanguageList = "7C4346A9-EFE0-4BFC-B229-393EDE415C85";
inline constexpr const char* kMetadata = "C5F8CBEA-5BAF-4877-8467-AA8C44FA4CCA";
inline constexpr const char* kMetadataLibrary = "44231C94-9498-49D1-A141-1D134E457054";
inline constexpr const char* kAudioMedia = "F8699E40-5B4D-11CF-A8FD-00805F5C442B";
inline constexpr const char* kVideoMedia = "BC19EFC0-5B4D-11CF-A8FD-00805F5C442B";
inline constexpr const char* kNoErrorCorrection = "20FB5700-5B55-11CF-A8FD-00805F5C442B";
inline constexpr const char* kAudioSpread = "BFC3CD50-618F-11CF-8BB2-00AA00B4E220";
inline constexpr const char* kReserved1 = "ABD3D211-A9BA-11CF-8EE6-00C00C205365";
inline constexpr const char* kReserved2 = "86D15241-311D-11D0-A3A4-00A0C90348F6";
}  // namespace id

// ---- text

// UTF-8 to UTF-16LE (surrogate pairs above U+FFFF); `nul` appends the terminating NUL the specification recommends.
inline Bytes wstr(std::string_view utf8, bool nul = true) {
    Bytes out;
    size_t i = 0;
    while (i < utf8.size()) {
        const unsigned char c = static_cast<unsigned char>(utf8[i]);
        uint32_t cp = c;
        size_t n = 1;
        if (c >= 0xF0) {
            cp = c & 0x07;
            n = 4;
        } else if (c >= 0xE0) {
            cp = c & 0x0F;
            n = 3;
        } else if (c >= 0xC0) {
            cp = c & 0x1F;
            n = 2;
        }
        if (i + n > utf8.size()) throw std::invalid_argument("truncated UTF-8");
        for (size_t k = 1; k < n; ++k) cp = (cp << 6) | (static_cast<unsigned char>(utf8[i + k]) & 0x3F);
        i += n;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            detail::put_le(out, 0xD800 + (cp >> 10), 2);
            detail::put_le(out, 0xDC00 + (cp & 0x3FF), 2);
        } else {
            detail::put_le(out, cp, 2);
        }
    }
    if (nul) detail::put_le(out, 0, 2);
    return out;
}

// ---- objects

// GUID, size (24 + payload), payload (specification 2.1).
inline Bytes object(std::string_view guid_text, const Bytes& payload) {
    Bytes b = guid(guid_text);
    detail::put_le(b, 24 + payload.size(), 8);
    detail::append(b, payload);
    return b;
}

// ---- attributes

enum ValueType : uint16_t { kString = 0, kBytes = 1, kBool = 2, kDword = 3, kQword = 4, kWord = 5, kGuid = 6 };

struct Attr {
    std::string name;
    uint16_t type = kString;
    std::string text;       // kString (UTF-8)
    uint64_t number = 0;    // kBool, kDword, kQword, kWord
    Bytes bytes;            // kBytes, kGuid (16 bytes)
    uint16_t stream = 0;    // Metadata and Metadata Library: 0 = the whole file
    uint16_t language = 0;  // Metadata Library: the index into the Language List
    bool nul = true;        // the terminating NUL of a string value and of the name
};

inline Attr string_attr(std::string name, std::string text) {
    Attr a;
    a.name = std::move(name);
    a.type = kString;
    a.text = std::move(text);
    return a;
}
inline Attr number_attr(std::string name, ValueType type, uint64_t v) {
    Attr a;
    a.name = std::move(name);
    a.type = type;
    a.number = v;
    return a;
}
inline Attr dword_attr(std::string name, uint32_t v) { return number_attr(std::move(name), kDword, v); }
inline Attr qword_attr(std::string name, uint64_t v) { return number_attr(std::move(name), kQword, v); }
inline Attr word_attr(std::string name, uint16_t v) { return number_attr(std::move(name), kWord, v); }
inline Attr bool_attr(std::string name, bool v) { return number_attr(std::move(name), kBool, v ? 1 : 0); }
inline Attr bytes_attr(std::string name, Bytes v) {
    Attr a;
    a.name = std::move(name);
    a.type = kBytes;
    a.bytes = std::move(v);
    return a;
}
inline Attr guid_attr(std::string name, std::string_view text) {
    Attr a;
    a.name = std::move(name);
    a.type = kGuid;
    a.bytes = guid(text);
    return a;
}

// The value bytes; BOOL is 32 bits in the Extended Content Description Object (3.11) and 16 bits in the Metadata and Metadata Library Objects
// (4.7, 4.8): `wide_bool` says which.
inline Bytes value_bytes(const Attr& a, bool wide_bool) {
    Bytes v;
    switch (a.type) {
        case kString: return wstr(a.text, a.nul);
        case kBytes:
        case kGuid: return a.bytes;
        case kBool: detail::put_le(v, a.number, wide_bool ? 4 : 2); return v;
        case kDword: detail::put_le(v, a.number, 4); return v;
        case kQword: detail::put_le(v, a.number, 8); return v;
        case kWord: detail::put_le(v, a.number, 2); return v;
        default: throw std::invalid_argument("unknown value type");
    }
}

// The Content Description Object (3.10): five lengths in bytes (title, author, copyright, description, rating), then the strings.
inline Bytes content_description(std::string_view title, std::string_view author, std::string_view copyright, std::string_view description,
                                 std::string_view rating, bool nul = true) {
    const std::string_view texts[5] = {title, author, copyright, description, rating};
    Bytes strings[5];
    Bytes payload;
    for (int i = 0; i < 5; ++i) {
        strings[i] = texts[i].empty() ? Bytes{} : wstr(texts[i], nul);
        detail::put_le(payload, strings[i].size(), 2);
    }
    for (const Bytes& s : strings) detail::append(payload, s);
    return object(id::kContentDescription, payload);
}

// The Extended Content Description Object (3.11): count, then name length (bytes), name, type, value length, value.
inline Bytes extended_content(const std::vector<Attr>& attrs) {
    Bytes payload;
    detail::put_le(payload, attrs.size(), 2);
    for (const Attr& a : attrs) {
        const Bytes name = wstr(a.name, a.nul);
        const Bytes value = value_bytes(a, true);
        detail::put_le(payload, name.size(), 2);
        detail::append(payload, name);
        detail::put_le(payload, a.type, 2);
        detail::put_le(payload, value.size(), 2);
        detail::append(payload, value);
    }
    return object(id::kExtendedContentDescription, payload);
}

// The Metadata Object (4.7) and the Metadata Library Object (4.8): count, then per record reserved or language index, stream number, name
// length, data type, data length (32 bits), name, data.
inline Bytes metadata_records(const char* guid_text, const std::vector<Attr>& attrs, bool library) {
    Bytes payload;
    detail::put_le(payload, attrs.size(), 2);
    for (const Attr& a : attrs) {
        const Bytes name = wstr(a.name, a.nul);
        const Bytes value = value_bytes(a, false);
        detail::put_le(payload, library ? a.language : 0, 2);
        detail::put_le(payload, a.stream, 2);
        detail::put_le(payload, name.size(), 2);
        detail::put_le(payload, a.type, 2);
        detail::put_le(payload, value.size(), 4);
        detail::append(payload, name);
        detail::append(payload, value);
    }
    return object(guid_text, payload);
}
inline Bytes metadata(const std::vector<Attr>& attrs) { return metadata_records(id::kMetadata, attrs, false); }
inline Bytes metadata_library(const std::vector<Attr>& attrs) { return metadata_records(id::kMetadataLibrary, attrs, true); }

// The value of a WM/Picture attribute (WM_PICTURE of the SDK, serialised as FFmpeg reads it: asf-sources.md 6): type, data size, MIME type and
// description (UTF-16LE, NUL-terminated), the picture data.
inline Bytes picture_value(uint8_t type, std::string_view mime, std::string_view description, const Bytes& data) {
    Bytes b;
    b.push_back(static_cast<std::byte>(type));
    detail::put_le(b, data.size(), 4);
    detail::append(b, wstr(mime));
    detail::append(b, wstr(description));
    detail::append(b, data);
    return b;
}

// The Language List Object (4.6): count, then length (bytes, one byte) and id string.
inline Bytes language_list(const std::vector<std::string>& ids) {
    Bytes payload;
    detail::put_le(payload, ids.size(), 2);
    for (const std::string& s : ids) {
        const Bytes w = wstr(s);
        detail::put_le(payload, w.size(), 1);
        detail::append(payload, w);
    }
    return object(id::kLanguageList, payload);
}

// The Codec List Object (3.5): one audio codec entry.
inline Bytes codec_list(std::string_view name, std::string_view description, const Bytes& information) {
    Bytes payload = guid(id::kReserved2);
    detail::put_le(payload, 1, 4);
    detail::put_le(payload, 2, 2);                                  // audio codec
    detail::put_le(payload, name.size() + 1, 2);                    // characters, with the NUL
    detail::append(payload, wstr(name));
    detail::put_le(payload, description.size() + 1, 2);
    detail::append(payload, wstr(description));
    detail::put_le(payload, information.size(), 2);
    detail::append(payload, information);
    return object(id::kCodecList, payload);
}

// The Padding Object (3.17): `n` bytes of filler after the 24 header bytes.
inline Bytes padding_object(size_t n) { return object(id::kPadding, Bytes(n, std::byte{0})); }

// The Stream Bitrate Properties Object (3.12).
inline Bytes stream_bitrates(const std::vector<std::pair<uint16_t, uint32_t>>& records) {
    Bytes payload;
    detail::put_le(payload, records.size(), 2);
    for (const auto& [stream, bitrate] : records) {
        detail::put_le(payload, stream & 0x7F, 2);
        detail::put_le(payload, bitrate, 4);
    }
    return object(id::kStreamBitrateProperties, payload);
}

// ---- the file

struct AudioSpec {
    uint16_t stream = 1;
    uint16_t format_tag = 0x0161;       // WMA v2 (11.1)
    uint16_t channels = 2;
    uint32_t sample_rate = 44100;
    uint32_t avg_bytes_per_second = 16000;
    uint16_t block_align = 743;
    uint16_t bits_per_sample = 16;
    bool wma_tail = true;               // dwSamplesPerBlock, wEncodeOptions, dwSuperBlockAlign (11.1.1)
    bool spread = true;                 // ASF_Audio_Spread with its error correction data (9.1.1)
    Bytes extra;                        // codec specific data instead of the WMA tail
};

struct FileSpec {
    AudioSpec audio;
    std::vector<Bytes> media_objects;               // the audio objects, in order (the bytes are the builder's pseudo-random data by default)
    uint32_t object_ms = 30;                        // presentation time step between objects
    uint32_t packet_size = 3200;                    // fixed (File Properties: minimum = maximum)
    bool multiple_payloads = false;                 // several payloads per packet (5.2.3.3)
    bool error_correction = false;                  // the 3-byte error correction data at the start of each packet (5.2.1)
    bool zero_padding_field = false;                // padding length field 0 although there is padding (multiple payloads; Windows Media Services)
    uint32_t preroll_ms = 3100;
    std::vector<Attr> extended;                     // Extended Content Description Object
    std::vector<Attr> metadata;                     // Metadata Object (in the Header Extension Object)
    std::vector<Attr> library;                      // Metadata Library Object (in the Header Extension Object)
    bool has_content = true;                        // Content Description Object
    std::string title, author, copyright, description, rating;
    std::vector<std::string> languages;             // Language List Object (in the Header Extension Object)
    std::vector<Bytes> extension_children;          // further raw objects inside the Header Extension Object
    std::vector<Bytes> header_children;             // further raw objects directly in the Header Object
    size_t header_padding = 0;                      // a Padding Object at the end of the Header Object (0: none)
    std::vector<Bytes> top_level_after_data;        // raw objects between the Data Object and the index
    bool simple_index = true;                       // a Simple Index Object with one entry per second
    bool broadcast = false;                         // the Broadcast flag; sizes and counts are then the values of an unfinished recording
    Bytes file_id = guid("0C9138E9-BD1B-4981-81C5-3AAB1D9F2E76");
};

struct Built {
    Bytes bytes;
    uint64_t header_size = 0;
    uint64_t data_offset = 0;
    uint64_t data_size = 0;
    uint64_t packet_count = 0;
    uint64_t media_bytes = 0;     // the bytes of all media objects
    uint32_t duration_ms = 0;     // the media duration the builder wrote (the play duration minus the preroll)
};

// n pseudo-random bytes for media object `index` (a fixed LCG: the same objects every run).
inline Bytes media_object(size_t index, size_t n) {
    Bytes b(n);
    uint32_t x = 0x9E3779B9u * static_cast<uint32_t>(index + 1);
    for (std::byte& c : b) {
        x = x * 1664525u + 1013904223u;
        c = static_cast<std::byte>(x >> 24);
    }
    return b;
}

namespace detail {

// One payload header and its data for a (fragment of a) media object (5.2.3.1): stream number with the key frame bit, media object number
// (BYTE), offset into the media object (DWORD), replicated data length (BYTE, 8) and the replicated data (object size, presentation time).
inline Bytes payload_head(uint16_t stream, bool key, uint8_t object_number, uint32_t offset, uint32_t object_size, uint32_t time_ms) {
    Bytes h;
    put_le(h, (stream & 0x7F) | (key ? 0x80 : 0), 1);
    put_le(h, object_number, 1);
    put_le(h, offset, 4);
    put_le(h, 8, 1);
    put_le(h, object_size, 4);
    put_le(h, time_ms, 4);
    return h;
}

}  // namespace detail

// The data packets of the media objects (5.2).  Returns the packets (each exactly spec.packet_size bytes) and the number of them.
inline std::pair<Bytes, uint64_t> packets(const FileSpec& spec) {
    using namespace detail;
    const size_t psize = spec.packet_size;
    const size_t ec = spec.error_correction ? 3 : 0;
    Bytes out;
    uint64_t count = 0;

    // The packet header up to the payloads (5.2.1, 5.2.2): the error correction data, the length type flags, the property flags, [padding
    // length of `pad_type` = 0 absent, 1 BYTE, 2 WORD], send time, duration.  The other length types are the ones of conforming content:
    // replicated data BYTE, offset DWORD, media object number BYTE, stream number BYTE.
    auto packet_start = [&](unsigned pad_type, size_t pad_field, bool multiple, uint32_t send_ms, uint32_t duration_ms) {
        Bytes p;
        if (spec.error_correction) {
            put_le(p, 0x82, 1);   // error correction present, length type 00, data length 2
            put_le(p, 0, 2);      // type 0 (uncorrected), number 0, cycle 0
        }
        put_le(p, (multiple ? 1 : 0) | (pad_type << 3), 1);
        put_le(p, 0x5D, 1);       // replicated data BYTE (01), offset DWORD (11), media object BYTE (01), stream number BYTE (01)
        if (pad_type == 1) put_le(p, pad_field, 1);
        if (pad_type == 2) put_le(p, pad_field, 2);
        put_le(p, send_ms, 4);
        put_le(p, duration_ms, 2);
        return p;
    };

    struct Pending { uint8_t number; uint32_t time; const Bytes* data; size_t done; };
    std::vector<Pending> work;
    for (size_t i = 0; i < spec.media_objects.size(); ++i)
        work.push_back({static_cast<uint8_t>(i & 0xFF), spec.preroll_ms + static_cast<uint32_t>(i) * spec.object_ms, &spec.media_objects[i], 0});

    const size_t fixed = ec + 2 + 6 + (spec.multiple_payloads ? 1 : 0) + 2;   // header with room for a WORD padding length, the payload flags byte
    const size_t head = 1 + 1 + 4 + 1 + 8 + (spec.multiple_payloads ? 2 : 0);   // one payload header
    size_t next = 0;
    while (next < work.size()) {
        std::vector<Bytes> payloads;   // header + data of each
        size_t used = 0;
        while (next < work.size()) {
            Pending& w = work[next];
            if (psize < fixed + used + head + 1) break;
            const size_t room = psize - fixed - used;
            const size_t take = std::min(room - head, w.data->size() - w.done);
            Bytes pl = payload_head(spec.audio.stream, true, w.number, static_cast<uint32_t>(w.done), static_cast<uint32_t>(w.data->size()), w.time);
            if (spec.multiple_payloads) put_le(pl, take, 2);   // payload length (WORD, 5.2.3.3)
            pl.insert(pl.end(), w.data->begin() + static_cast<std::ptrdiff_t>(w.done), w.data->begin() + static_cast<std::ptrdiff_t>(w.done + take));
            used += pl.size();
            payloads.push_back(std::move(pl));
            w.done += take;
            if (w.done == w.data->size()) ++next;
            if (!spec.multiple_payloads) break;
        }
        if (payloads.empty()) throw std::logic_error("the packet size is too small for one payload");
        const size_t body = used + (spec.multiple_payloads ? 1 : 0);
        const uint32_t send_ms = static_cast<uint32_t>(count) * spec.object_ms;

        // The padding is what the packet has left; its length field is absent when there is none, a BYTE up to 255, else a WORD.  With
        // zero_padding_field the field is present and 0 although there is padding (Windows Media Services writes such packets).
        unsigned pad_type = 0;
        size_t padding = psize - packet_start(0, 0, spec.multiple_payloads, 0, 0).size() - body;
        if (padding > 0 || spec.zero_padding_field) {
            if (padding >= 1 && padding - 1 <= 255) {
                pad_type = 1;
                padding -= 1;
            } else if (padding >= 2) {
                pad_type = 2;
                padding -= 2;
            }
        }
        const Bytes start = packet_start(pad_type, spec.zero_padding_field ? 0 : padding, spec.multiple_payloads, send_ms, spec.object_ms);
        Bytes packet = start;
        if (spec.multiple_payloads) put_le(packet, static_cast<uint64_t>(payloads.size()) | (2u << 6), 1);   // payload length type WORD
        for (const Bytes& pl : payloads) append(packet, pl);
        packet.insert(packet.end(), padding, std::byte{0});
        if (packet.size() != psize) throw std::logic_error("packet size mismatch");
        append(out, packet);
        ++count;
    }
    return {out, count};
}

// The whole file: Header Object (File Properties, Stream Properties, Header Extension, Content Description, Extended Content Description,
// Padding), Data Object, further top-level objects, Simple Index Object.  The sizes, the packet count and the durations are computed.
inline Built build(FileSpec spec) {
    using namespace detail;
    if (spec.media_objects.empty()) {
        for (size_t i = 0; i < 40; ++i) spec.media_objects.push_back(media_object(i, spec.audio.block_align * 2));
    }
    Built r;
    auto [packet_bytes, packet_count] = packets(spec);
    r.packet_count = packet_count;
    for (const Bytes& m : spec.media_objects) r.media_bytes += m.size();

    // media duration: the objects at object_ms apart, the last one lasting object_ms
    r.duration_ms = static_cast<uint32_t>(spec.media_objects.size()) * spec.object_ms;
    const uint64_t play_100ns = (static_cast<uint64_t>(r.duration_ms) + spec.preroll_ms) * 10000ull;
    const uint64_t send_100ns = packet_count * spec.object_ms * 10000ull;

    // Stream Properties Object (3.3) with the audio type-specific data (9.1)
    Bytes wfx;
    put_le(wfx, spec.audio.format_tag, 2);
    put_le(wfx, spec.audio.channels, 2);
    put_le(wfx, spec.audio.sample_rate, 4);
    put_le(wfx, spec.audio.avg_bytes_per_second, 4);
    put_le(wfx, spec.audio.block_align, 2);
    put_le(wfx, spec.audio.bits_per_sample, 2);
    Bytes tail = spec.audio.extra;
    if (spec.audio.wma_tail && spec.audio.extra.empty()) {
        put_le(tail, 0, 4);   // dwSamplesPerBlock
        put_le(tail, 1, 2);   // wEncodeOptions
        put_le(tail, 0, 4);   // dwSuperBlockAlign
    }
    put_le(wfx, tail.size(), 2);
    append(wfx, tail);
    Bytes ec_data;
    if (spec.audio.spread) {
        put_le(ec_data, 1, 1);                                  // span
        put_le(ec_data, spec.audio.block_align, 2);             // virtual packet length
        put_le(ec_data, spec.audio.block_align, 2);             // virtual chunk length
        put_le(ec_data, 1, 2);                                  // silence data length
        put_le(ec_data, 0, 1);                                  // silence data
    }
    Bytes sp = guid(id::kAudioMedia);
    append(sp, guid(spec.audio.spread ? id::kAudioSpread : id::kNoErrorCorrection));
    put_le(sp, 0, 8);                       // time offset
    put_le(sp, wfx.size(), 4);
    put_le(sp, ec_data.size(), 4);
    put_le(sp, spec.audio.stream & 0x7F, 2);
    put_le(sp, 0, 4);                       // reserved
    append(sp, wfx);
    append(sp, ec_data);
    const Bytes stream_props = object(id::kStreamProperties, sp);

    // Header Extension Object (3.4): the children in one gap-free run
    Bytes ext_children;
    if (!spec.languages.empty()) append(ext_children, language_list(spec.languages));
    if (!spec.metadata.empty()) append(ext_children, metadata(spec.metadata));
    if (!spec.library.empty()) append(ext_children, metadata_library(spec.library));
    for (const Bytes& c : spec.extension_children) append(ext_children, c);
    Bytes ext = guid(id::kReserved1);
    put_le(ext, 6, 2);
    put_le(ext, ext_children.size(), 4);
    append(ext, ext_children);
    const Bytes header_ext = object(id::kHeaderExtension, ext);

    std::vector<Bytes> children;
    children.push_back({});   // File Properties: filled in once the file size is known
    children.push_back(stream_props);
    children.push_back(header_ext);
    if (spec.has_content) children.push_back(content_description(spec.title, spec.author, spec.copyright, spec.description, spec.rating));
    if (!spec.extended.empty()) children.push_back(extended_content(spec.extended));
    for (const Bytes& c : spec.header_children) children.push_back(c);
    if (spec.header_padding > 0) children.push_back(padding_object(spec.header_padding - 24));

    auto file_properties = [&](uint64_t file_size) {
        Bytes p = spec.file_id;
        put_le(p, spec.broadcast ? 0 : file_size, 8);
        put_le(p, 116444736000000000ull, 8);                // creation date: 1970-01-01 in 100 ns since 1601
        put_le(p, spec.broadcast ? 0xFFFFFFFFull : packet_count, 8);
        put_le(p, spec.broadcast ? 0 : play_100ns, 8);
        put_le(p, spec.broadcast ? 0 : send_100ns, 8);
        put_le(p, spec.preroll_ms, 8);
        put_le(p, (spec.broadcast ? 1 : 0) | 2, 4);         // flags: Broadcast, Seekable
        put_le(p, spec.packet_size, 4);
        put_le(p, spec.packet_size, 4);
        put_le(p, spec.audio.avg_bytes_per_second * 8, 4);
        return object(id::kFileProperties, p);
    };
    children[0] = file_properties(0);

    auto header_of = [&]() {
        Bytes body;
        for (const Bytes& c : children) append(body, c);
        Bytes h = guid(id::kHeader);
        put_le(h, 30 + body.size(), 8);
        put_le(h, children.size(), 4);
        put_le(h, 1, 1);   // reserved1
        put_le(h, 2, 1);   // reserved2
        append(h, body);
        return h;
    };
    const Bytes header_probe = header_of();
    r.header_size = header_probe.size();

    // the Data Object (5.1): 50 header bytes, then the packets
    Bytes data = guid(id::kData);
    put_le(data, 50 + packet_bytes.size(), 8);
    append(data, spec.file_id);
    put_le(data, spec.broadcast ? 0 : packet_count, 8);
    put_le(data, 0x0101, 2);
    append(data, packet_bytes);
    r.data_offset = r.header_size;
    r.data_size = data.size();

    Bytes tail_objects;
    for (const Bytes& o : spec.top_level_after_data) append(tail_objects, o);
    if (spec.simple_index) {
        Bytes si = spec.file_id;
        put_le(si, 10000000, 8);   // one entry per second
        const uint32_t entries = static_cast<uint32_t>((r.duration_ms + spec.preroll_ms) / 1000 + 1);
        put_le(si, 0, 4);          // maximum packet count: none above 0
        put_le(si, entries, 4);
        for (uint32_t i = 0; i < entries; ++i) {
            put_le(si, 0, 4);      // packet number
            put_le(si, 1, 2);      // packet count
        }
        append(tail_objects, object(id::kSimpleIndex, si));
    }

    const uint64_t file_size = r.header_size + data.size() + tail_objects.size();
    children[0] = file_properties(file_size);
    r.bytes = header_of();
    append(r.bytes, data);
    append(r.bytes, tail_objects);
    return r;
}

// Gives the Data Object of an unfinished recording its size as a recorder leaves it (the 50 bytes of the bare header, `broadcast` set).
inline Bytes unfinished_recording(Built b) {
    // the Data Object size field is at data_offset + 16
    const uint64_t fifty = 50;
    for (int i = 0; i < 8; ++i) b.bytes[static_cast<size_t>(b.data_offset) + 16 + static_cast<size_t>(i)] = static_cast<std::byte>((fifty >> (8 * i)) & 0xFF);
    return b.bytes;
}

// A ByteSource over a vector (the builder's files are small).
class MemorySource final : public ag4::ByteSource {
public:
    explicit MemorySource(Bytes bytes) : bytes_(std::move(bytes)) {}
    uint64_t size() const override { return bytes_.size(); }
    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
        if (offset >= bytes_.size()) return 0;
        const size_t n = static_cast<size_t>(std::min<uint64_t>(dst.size(), bytes_.size() - offset));
        std::memcpy(dst.data(), bytes_.data() + offset, n);
        return n;
    }

private:
    Bytes bytes_;
};

}  // namespace testsupport::asfb
