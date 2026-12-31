// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/asf_object.hpp"

#include "abi/guard.hpp"
#include "text/encoding.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

namespace ag4 {
namespace {

unsigned u8(std::byte b) noexcept { return static_cast<unsigned>(b); }

// `at` is a position inside the span: the callers check it against the size first (a uint64_t so that positions computed in 64 bits need no cast on 32-bit builds)
uint64_t le(std::span<const std::byte> b, uint64_t at, size_t n) noexcept {
    uint64_t v = 0;
    for (size_t i = n; i-- > 0;) v = (v << 8) | u8(b[static_cast<size_t>(at) + i]);
    return v;
}

AsfGuid guid_at(std::span<const std::byte> b, uint64_t at) noexcept {
    AsfGuid g{};
    std::copy_n(b.begin() + static_cast<std::ptrdiff_t>(at), 16, g.begin());
    return g;
}

// "0x9", "0x1F0": the value in hexadecimal without leading zeros.
std::string hex32(uint32_t v) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string s;
    for (int i = 28; i >= 0; i -= 4) {
        const unsigned d = (v >> i) & 15u;
        if (!s.empty() || d != 0 || i == 0) s.push_back(kHex[d]);
    }
    return "0x" + s;
}

void problem(std::vector<std::string>* sink, std::string text) {
    if (sink) sink->push_back(std::move(text));
}

}  // namespace

std::string asf_guid_text(const AsfGuid& g) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    // the order of the text: Data1 (4 bytes, reversed), Data2 (2, reversed), Data3 (2, reversed), then the 8 bytes of Data4
    static constexpr int kOrder[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
    std::string out;
    out.reserve(36);
    for (int i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) out.push_back('-');
        const unsigned b = u8(g[static_cast<size_t>(kOrder[i])]);
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 15]);
    }
    return out;
}

AsfObjectWalk walk_asf_objects(const ByteSource& src, uint64_t begin, uint64_t end, uint32_t max_objects, Budget& budget) {
    AsfObjectWalk walk;
    end = std::min(end, src.size());
    uint64_t pos = std::min(begin, end);
    while (pos < end) {
        if (walk.objects.size() >= max_objects)
            throw Failure(AG4_LIMIT_EXCEEDED, "more than " + std::to_string(max_objects) + " ASF objects in one run", static_cast<int64_t>(pos));
        budget.memory.add(memory_bytes<AsfObject>());
        AsfObject o;
        const uint64_t room = end - pos;
        if (room < kAsfObjectHeader) {
            o.range = {pos, room};
            o.payload = {end, 0};
            o.problem = AsfProblem::TrailingBytes;
            walk.objects.push_back(o);
            walk.complete = false;
            break;
        }
        const Chunk h = read_chunk(src, pos, static_cast<size_t>(kAsfObjectHeader));
        if (h.data.size() < kAsfObjectHeader) {   // the source is shorter than its size said
            o.range = {pos, room};
            o.payload = {end, 0};
            o.problem = AsfProblem::TrailingBytes;
            walk.objects.push_back(o);
            walk.complete = false;
            break;
        }
        o.guid = guid_at(h.data, 0);
        o.declared = le(h.data, 16, 8);
        if (o.declared < kAsfObjectHeader) {
            o.range = {pos, room};
            o.payload = {pos + kAsfObjectHeader, room - kAsfObjectHeader};
            o.problem = AsfProblem::SizeTooSmall;
            walk.objects.push_back(o);
            walk.complete = false;
            break;
        }
        if (o.declared > room) {
            o.range = {pos, room};
            o.payload = {pos + kAsfObjectHeader, room - kAsfObjectHeader};
            o.problem = AsfProblem::PastParent;
            walk.objects.push_back(o);
            walk.complete = false;
            break;
        }
        o.range = {pos, o.declared};
        o.payload = {pos + kAsfObjectHeader, o.declared - kAsfObjectHeader};
        walk.objects.push_back(o);
        pos += o.declared;
    }
    return walk;
}

std::optional<AsfHeaderInfo> parse_asf_header(std::span<const std::byte> bytes, std::vector<std::string>* problems) {
    if (bytes.size() < kAsfHeaderFixed || guid_at(bytes, 0) != asf_id::kHeader) return std::nullopt;
    AsfHeaderInfo h;
    h.size = le(bytes, 16, 8);
    h.count = static_cast<uint32_t>(le(bytes, 24, 4));
    h.reserved1 = static_cast<uint8_t>(u8(bytes[28]));
    h.reserved2 = static_cast<uint8_t>(u8(bytes[29]));
    if (h.size < kAsfHeaderFixed) problem(problems, "the Header Object declares " + std::to_string(h.size) + " bytes (at least 30)");
    if (h.reserved2 != 2) problem(problems, "the second reserved byte of the Header Object is " + std::to_string(h.reserved2) + " (2 expected)");
    return h;
}

std::optional<AsfFileProperties> parse_asf_file_properties(std::span<const std::byte> p, std::vector<std::string>* problems) {
    if (p.size() < kAsfFilePropertiesPayload) return std::nullopt;
    AsfFileProperties f;
    f.file_id = guid_at(p, 0);
    f.file_size = le(p, 16, 8);
    f.creation_100ns = le(p, 24, 8);
    f.packets = le(p, 32, 8);
    f.play_duration_100ns = le(p, 40, 8);
    f.send_duration_100ns = le(p, 48, 8);
    f.preroll_ms = le(p, 56, 8);
    f.flags = static_cast<uint32_t>(le(p, 64, 4));
    f.min_packet = static_cast<uint32_t>(le(p, 68, 4));
    f.max_packet = static_cast<uint32_t>(le(p, 72, 4));
    f.max_bitrate = static_cast<uint32_t>(le(p, 76, 4));
    if ((f.flags >> 2) != 0) problem(problems, "reserved flag bits are set in the File Properties Object (flags " + hex32(f.flags) + ")");
    if (f.min_packet != f.max_packet)
        problem(problems, "the minimum packet size " + std::to_string(f.min_packet) + " differs from the maximum " + std::to_string(f.max_packet));
    return f;
}

std::optional<AsfStreamProperties> parse_asf_stream_properties(std::span<const std::byte> p, std::vector<std::string>* problems) {
    if (p.size() < kAsfStreamPropertiesPayload) return std::nullopt;
    AsfStreamProperties s;
    s.stream_type = guid_at(p, 0);
    s.error_correction = guid_at(p, 16);
    s.time_offset = le(p, 32, 8);
    const uint64_t ts = le(p, 40, 4);
    const uint64_t ec = le(p, 44, 4);
    const uint64_t flags = le(p, 48, 2);
    // reserved DWORD at 50
    if (ts > p.size() - kAsfStreamPropertiesPayload || ec > p.size() - kAsfStreamPropertiesPayload - ts) return std::nullopt;
    s.number = static_cast<uint8_t>(flags & 0x7F);
    s.encrypted = (flags & 0x8000) != 0;
    s.type_specific_size = static_cast<uint32_t>(ts);
    if (s.stream_type == asf_id::kAudioMedia)
        s.kind = AsfStreamKind::Audio;
    else if (s.stream_type == asf_id::kVideoMedia)
        s.kind = AsfStreamKind::Video;
    else if (s.stream_type == asf_id::kCommandMedia)
        s.kind = AsfStreamKind::Command;
    if (s.number == 0) problem(problems, "a Stream Properties Object with stream number 0");
    if (s.kind == AsfStreamKind::Audio) {
        const std::span<const std::byte> t = p.subspan(kAsfStreamPropertiesPayload, static_cast<size_t>(ts));
        if (t.size() < 16) {
            problem(problems, "the audio type-specific data of stream " + std::to_string(s.number) + " are " + std::to_string(t.size()) +
                                  " bytes (a WAVEFORMATEX has at least 16)");
        } else {
            AsfAudioFormat a;
            a.format_tag = static_cast<uint16_t>(le(t, 0, 2));
            a.channels = static_cast<uint16_t>(le(t, 2, 2));
            a.sample_rate = static_cast<uint32_t>(le(t, 4, 4));
            a.avg_bytes_per_second = static_cast<uint32_t>(le(t, 8, 4));
            a.block_align = static_cast<uint16_t>(le(t, 12, 2));
            a.bits_per_sample = static_cast<uint16_t>(le(t, 14, 2));
            if (t.size() >= 18) {
                a.extra_size = static_cast<uint16_t>(le(t, 16, 2));
                const uint64_t there = t.size() - 18;
                a.extra_available = static_cast<uint16_t>(std::min<uint64_t>(a.extra_size, there));
                if (a.extra_size != there)
                    problem(problems, "cbSize " + std::to_string(a.extra_size) + " of stream " + std::to_string(s.number) + " does not match the " +
                                          std::to_string(there) + " bytes behind the WAVEFORMATEX");
            } else {
                problem(problems, "the WAVEFORMATEX of stream " + std::to_string(s.number) + " has no cbSize field");
            }
            s.audio = a;
        }
    }
    return s;
}

std::optional<AsfExtendedStream> parse_asf_extended_stream(std::span<const std::byte> p, std::vector<std::string>* problems) {
    constexpr size_t kFixed = 64;   // start, end, seven DWORDs, flags, stream number, language index, average time, the two counts
    if (p.size() < kFixed) return std::nullopt;
    AsfExtendedStream e;
    e.start_ms = le(p, 0, 8);
    e.end_ms = le(p, 8, 8);
    e.data_bitrate = static_cast<uint32_t>(le(p, 16, 4));
    e.number = static_cast<uint16_t>(le(p, 48, 2));
    const uint64_t names = le(p, 60, 2);
    const uint64_t systems = le(p, 62, 2);
    uint64_t pos = kFixed;
    for (uint64_t i = 0; i < names; ++i) {   // language index u16, name length u16 (bytes), name
        if (p.size() - pos < 4) return std::nullopt;
        const uint64_t n = le(p, pos + 2, 2);
        if (n > p.size() - pos - 4) return std::nullopt;
        pos += 4 + n;
    }
    for (uint64_t i = 0; i < systems; ++i) {   // GUID, data size u16, info length u32, info
        if (p.size() - pos < 22) return std::nullopt;
        const uint64_t n = le(p, pos + 18, 4);
        if (n > p.size() - pos - 22) return std::nullopt;
        pos += 22 + n;
    }
    if (p.size() - pos >= kAsfObjectHeader && guid_at(p, pos) == asf_id::kStreamProperties) {
        const uint64_t size = le(p, pos + 16, 8);
        if (size >= kAsfObjectHeader && size <= p.size() - pos) e.embedded = {pos, size};
        else problem(problems, "the Stream Properties Object inside an Extended Stream Properties Object does not fit");
    }
    return e;
}

std::optional<AsfHeaderExtension> parse_asf_header_extension(std::span<const std::byte> p, std::vector<std::string>* problems) {
    return parse_asf_header_extension(p, p.size(), problems);
}

std::optional<AsfHeaderExtension> parse_asf_header_extension(std::span<const std::byte> p, uint64_t payload_size, std::vector<std::string>* problems) {
    constexpr size_t kFixed = 22;   // reserved GUID, reserved WORD, data size
    if (p.size() < kFixed || payload_size < kFixed) return std::nullopt;
    AsfHeaderExtension h;
    if (guid_at(p, 0) != asf_id::kReserved1) problem(problems, "the reserved GUID of the Header Extension Object is not ASF_Reserved_1");
    const uint64_t r2 = le(p, 16, 2);
    if (r2 != 6) problem(problems, "reserved field 2 of the Header Extension Object is " + std::to_string(r2) + " (6 expected)");
    h.data_size = static_cast<uint32_t>(le(p, 18, 4));
    const uint64_t room = payload_size - kFixed;
    if (h.data_size != room)
        problem(problems, "the Header Extension Object declares " + std::to_string(h.data_size) + " bytes of data, the object holds " + std::to_string(room));
    h.data = {kFixed, std::min<uint64_t>(h.data_size, room)};
    return h;
}

std::vector<std::string> parse_asf_language_list(std::span<const std::byte> p, Budget& budget, std::vector<std::string>* problems) {
    std::vector<std::string> out;
    if (p.size() < 2) {
        problem(problems, "the Language List Object is too short for its count");
        return out;
    }
    const uint64_t count = le(p, 0, 2);
    size_t pos = 2;
    for (uint64_t i = 0; i < count; ++i) {
        if (pos >= p.size()) {
            problem(problems, "the Language List Object holds fewer languages than its count says");
            break;
        }
        const size_t n = u8(p[pos]);
        if (n > p.size() - pos - 1) {
            problem(problems, "a language id runs past the end of the Language List Object");
            break;
        }
        budget.memory.add(memory_bytes<std::string>());   // the string object in the list
        DecodedText t = decode_text_charged(p.subspan(pos + 1, n), Encoding::Utf16Bom, TextFallback::Latin1, budget);
        while (!t.utf8.empty() && t.utf8.back() == '\0') t.utf8.pop_back();
        out.push_back(std::move(t.utf8));
        pos += 1 + n;
    }
    return out;
}

std::optional<AsfDataHeader> parse_asf_data_header(std::span<const std::byte> p, std::vector<std::string>* problems) {
    if (p.size() < 26) return std::nullopt;
    AsfDataHeader d;
    d.file_id = guid_at(p, 0);
    d.total_packets = le(p, 16, 8);
    d.reserved = static_cast<uint16_t>(le(p, 24, 2));
    if (d.reserved != 0x0101) problem(problems, "the reserved field of the Data Object is not 0x0101");
    return d;
}

}  // namespace ag4
