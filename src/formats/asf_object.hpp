// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The objects of an ASF file (M2.6d, digest docs/formats/asf-sources.md sections 1 to 4, plan Decisions 4, 6 and 7): the GUIDs, the walk over a
// run of objects (GUID, 64-bit size including the 24 header bytes), and the parsers of the header objects the reader needs for the audio
// properties and the layout (the Header Object itself, File Properties, Stream Properties and Extended Stream Properties, the Header Extension
// Object, the Data Object's 26 bytes after its object header).  The attribute objects have their own codec (src/tags/asf_attributes).
//
// Pure functions of bytes or of a ByteSource; every size from the file is checked against the container in 64-bit arithmetic (L3) and the walk is
// bounded by a count and the memory budget (L11).  What a parser finds outside the rules of the specification it reports as text in `problems`;
// the values are kept, the reader decides what to do with them.

#include "core/budget.hpp"
#include "io/source.hpp"
#include "model/range.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace ag4 {

// A GUID as it is stored in a file: Data1 to Data3 little endian, Data4 as written (a Windows GUID).
using AsfGuid = std::array<std::byte, 16>;

// "75B22630-668E-11CF-A6D9-00AA0062CE6C" -> the 16 bytes of the file.  A compile-time function: a malformed text does not compile.
constexpr AsfGuid asf_guid(const char (&text)[37]) {
    const auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        throw std::invalid_argument("not a hexadecimal digit");
    };
    std::array<unsigned, 16> in{};   // the 16 bytes in the order of the text
    size_t n = 0;
    for (size_t i = 0; i < 36;) {
        if (text[i] == '-') {
            if (i != 8 && i != 13 && i != 18 && i != 23) throw std::invalid_argument("a dash in the wrong place");
            ++i;
            continue;
        }
        in[n++] = static_cast<unsigned>(hex(text[i]) * 16 + hex(text[i + 1]));
        i += 2;
    }
    if (n != 16) throw std::invalid_argument("a GUID has 16 bytes");
    AsfGuid out{};
    for (size_t i = 0; i < 4; ++i) out[i] = static_cast<std::byte>(in[3 - i]);
    for (size_t i = 0; i < 2; ++i) out[4 + i] = static_cast<std::byte>(in[5 - i]);
    for (size_t i = 0; i < 2; ++i) out[6 + i] = static_cast<std::byte>(in[7 - i]);
    for (size_t i = 8; i < 16; ++i) out[i] = static_cast<std::byte>(in[i]);
    return out;
}

// Upper-case text of a GUID, "75B22630-668E-11CF-A6D9-00AA0062CE6C" (for diagnostics and the layout).
std::string asf_guid_text(const AsfGuid& guid);

namespace asf_id {
inline constexpr AsfGuid kHeader = asf_guid("75B22630-668E-11CF-A6D9-00AA0062CE6C");
inline constexpr AsfGuid kData = asf_guid("75B22636-668E-11CF-A6D9-00AA0062CE6C");
inline constexpr AsfGuid kSimpleIndex = asf_guid("33000890-E5B1-11CF-89F4-00A0C90349CB");
inline constexpr AsfGuid kIndex = asf_guid("D6E229D3-35DA-11D1-9034-00A0C90349BE");
inline constexpr AsfGuid kMediaObjectIndex = asf_guid("FEB103F8-12AD-4C64-840F-2A1D2F7AD48C");
inline constexpr AsfGuid kTimecodeIndex = asf_guid("3CB73FD0-0C4A-4803-953D-EDF7B6228F0C");
inline constexpr AsfGuid kFileProperties = asf_guid("8CABDCA1-A947-11CF-8EE4-00C00C205365");
inline constexpr AsfGuid kStreamProperties = asf_guid("B7DC0791-A9B7-11CF-8EE6-00C00C205365");
inline constexpr AsfGuid kHeaderExtension = asf_guid("5FBF03B5-A92E-11CF-8EE3-00C00C205365");
inline constexpr AsfGuid kCodecList = asf_guid("86D15240-311D-11D0-A3A4-00A0C90348F6");
inline constexpr AsfGuid kScriptCommand = asf_guid("1EFB1A30-0B62-11D0-A39B-00A0C90348F6");
inline constexpr AsfGuid kMarker = asf_guid("F487CD01-A951-11CF-8EE6-00C00C205365");
inline constexpr AsfGuid kBitrateMutualExclusion = asf_guid("D6E229DC-35DA-11D1-9034-00A0C90349BE");
inline constexpr AsfGuid kErrorCorrection = asf_guid("75B22635-668E-11CF-A6D9-00AA0062CE6C");
inline constexpr AsfGuid kContentDescription = asf_guid("75B22633-668E-11CF-A6D9-00AA0062CE6C");
inline constexpr AsfGuid kExtendedContentDescription = asf_guid("D2D0A440-E307-11D2-97F0-00A0C95EA850");
inline constexpr AsfGuid kContentBranding = asf_guid("2211B3FA-BD23-11D2-B4B7-00A0C955FC6E");
inline constexpr AsfGuid kStreamBitrateProperties = asf_guid("7BF875CE-468D-11D1-8D82-006097C9A2B2");
inline constexpr AsfGuid kContentEncryption = asf_guid("2211B3FB-BD23-11D2-B4B7-00A0C955FC6E");
inline constexpr AsfGuid kExtendedContentEncryption = asf_guid("298AE614-2622-4C17-B935-DAE07EE9289C");
inline constexpr AsfGuid kDigitalSignature = asf_guid("2211B3FC-BD23-11D2-B4B7-00A0C955FC6E");
inline constexpr AsfGuid kPadding = asf_guid("1806D474-CADF-4509-A4BA-9AABCB96AAE8");
inline constexpr AsfGuid kExtendedStreamProperties = asf_guid("14E6A5CB-C672-4332-8399-A96952065B5A");
inline constexpr AsfGuid kLanguageList = asf_guid("7C4346A9-EFE0-4BFC-B229-393EDE415C85");
inline constexpr AsfGuid kMetadata = asf_guid("C5F8CBEA-5BAF-4877-8467-AA8C44FA4CCA");
inline constexpr AsfGuid kMetadataLibrary = asf_guid("44231C94-9498-49D1-A141-1D134E457054");
inline constexpr AsfGuid kIndexParameters = asf_guid("D6E229DF-35DA-11D1-9034-00A0C90349BE");
inline constexpr AsfGuid kMediaObjectIndexParameters = asf_guid("6B203BAD-3F11-48E4-ACA8-D7613DE2CFA7");
inline constexpr AsfGuid kTimecodeIndexParameters = asf_guid("F55E496D-9797-4B5D-8C8B-604DFE9BFB24");
inline constexpr AsfGuid kAdvancedContentEncryption = asf_guid("43058533-6981-49E6-9B74-AD12CB86D58C");
// The Compatibility Object (4.12: profile 2, mode 1).  The specification's GUID table (10.3) prints the Header Object's GUID for it, an evident error; this
// GUID is the one that stands in front of that layout (size 26, profile 2, mode 1) in real files, not the text of any specification (asf-sources.md 9).
inline constexpr AsfGuid kCompatibility = asf_guid("26F18B5D-4584-47EC-9F5F-0E651F0452C9");
inline constexpr AsfGuid kAudioMedia = asf_guid("F8699E40-5B4D-11CF-A8FD-00805F5C442B");
inline constexpr AsfGuid kVideoMedia = asf_guid("BC19EFC0-5B4D-11CF-A8FD-00805F5C442B");
inline constexpr AsfGuid kCommandMedia = asf_guid("59DACFC0-59E6-11D0-A3AC-00A0C90348F6");
inline constexpr AsfGuid kReserved1 = asf_guid("ABD3D211-A9BA-11CF-8EE6-00C00C205365");
}  // namespace asf_id

// What is wrong with an object in a walk (None: nothing).
enum class AsfProblem : uint8_t {
    None = 0,
    TrailingBytes,   // fewer than 24 bytes left in the container: no object header
    SizeTooSmall,    // the size is below the 24 header bytes
    PastParent,      // the size runs past the end of the container
};

inline constexpr uint64_t kAsfObjectHeader = 24;

struct AsfObject {
    AsfGuid guid{};                 // zeros for "trailing bytes"
    ByteRange range;                // the whole object, header included; clamped to the end of the container (PastParent, SizeTooSmall: the rest)
    ByteRange payload;              // behind the 24 header bytes; clamped like `range`; for trailing bytes empty, at the end of the container
    uint64_t declared = 0;          // the size as the file states it
    AsfProblem problem = AsfProblem::None;
};

struct AsfObjectWalk {
    std::vector<AsfObject> objects;
    bool complete = true;           // the objects fill the container exactly (no problem)
};

// The objects in [begin, end) (end limited to the size of the source).  An object whose size is below 24 or past `end`, and fewer than 24 trailing
// bytes, end the walk: that object is listed with its problem (range clamped to the rest of the container) and `complete` is false.  More than
// `max_objects` objects: Failure(AG4_LIMIT_EXCEEDED).  Reads 24 bytes per object; each object kept is charged to budget.memory.
AsfObjectWalk walk_asf_objects(const ByteSource& src, uint64_t begin, uint64_t end, uint32_t max_objects, Budget& budget);

// ---- the Header Object (3.1): GUID, size, number of header objects, reserved1 (1), reserved2 (2)

inline constexpr uint64_t kAsfHeaderFixed = 30;

struct AsfHeaderInfo {
    uint64_t size = 0;
    uint32_t count = 0;
    uint8_t reserved1 = 0;
    uint8_t reserved2 = 0;
};

// The 30 bytes of the Header Object; nullopt if fewer than 30 bytes or the GUID is not ASF_Header_Object.  `problems`: reserved2 is not 2, the size is
// below 30.
std::optional<AsfHeaderInfo> parse_asf_header(std::span<const std::byte> bytes, std::vector<std::string>* problems = nullptr);

// ---- File Properties (3.2)

struct AsfFileProperties {
    AsfGuid file_id{};
    uint64_t file_size = 0;
    uint64_t creation_100ns = 0;
    uint64_t packets = 0;
    uint64_t play_duration_100ns = 0;
    uint64_t send_duration_100ns = 0;
    uint64_t preroll_ms = 0;
    uint32_t flags = 0;
    uint32_t min_packet = 0;
    uint32_t max_packet = 0;
    uint32_t max_bitrate = 0;
    bool broadcast() const noexcept { return (flags & 1u) != 0; }
    bool seekable() const noexcept { return (flags & 2u) != 0; }
};

inline constexpr uint64_t kAsfFilePropertiesPayload = 80;   // the object is at least 104 bytes

// The payload of the object (behind its 24 header bytes); nullopt if shorter than 80 bytes.  `problems`: reserved flag bits, packet sizes that differ.
std::optional<AsfFileProperties> parse_asf_file_properties(std::span<const std::byte> payload, std::vector<std::string>* problems = nullptr);

// ---- Stream Properties (3.3) with the audio type-specific data (9.1)

enum class AsfStreamKind : uint8_t { Other = 0, Audio, Video, Command };

struct AsfAudioFormat {
    uint16_t format_tag = 0;
    uint16_t channels = 0;
    uint32_t sample_rate = 0;
    uint32_t avg_bytes_per_second = 0;
    uint16_t block_align = 0;
    uint16_t bits_per_sample = 0;
    uint16_t extra_size = 0;        // cbSize as stored
    uint16_t extra_available = 0;   // the codec specific bytes that are there (min(cbSize, what the type-specific data hold))
};

struct AsfStreamProperties {
    uint8_t number = 0;
    bool encrypted = false;
    AsfStreamKind kind = AsfStreamKind::Other;
    AsfGuid stream_type{};
    AsfGuid error_correction{};
    uint64_t time_offset = 0;
    uint32_t type_specific_size = 0;
    std::optional<AsfAudioFormat> audio;   // an audio stream whose type-specific data hold a WAVEFORMATEX (at least 16 bytes)
};

inline constexpr uint64_t kAsfStreamPropertiesPayload = 54;   // the object is at least 78 bytes

// The payload of the object; nullopt if shorter than 54 bytes or the type-specific data do not fit.  `problems`: stream number 0, an audio
// stream whose type-specific data are shorter than a WAVEFORMATEX, a cbSize that does not match.
std::optional<AsfStreamProperties> parse_asf_stream_properties(std::span<const std::byte> payload, std::vector<std::string>* problems = nullptr);

// ---- Extended Stream Properties (4.1)

struct AsfExtendedStream {
    uint16_t number = 0;
    uint64_t start_ms = 0;
    uint64_t end_ms = 0;
    uint32_t data_bitrate = 0;
    ByteRange embedded;   // the Stream Properties Object inside it, relative to the start of the payload (empty: none)
};

// The payload of the object; nullopt if shorter than the fixed 64 bytes or the name and extension system lists do not fit.  `embedded` is the object that
// follows them if it is a Stream Properties Object that fits.
std::optional<AsfExtendedStream> parse_asf_extended_stream(std::span<const std::byte> payload, std::vector<std::string>* problems = nullptr);

// ---- Header Extension Object (3.4)

struct AsfHeaderExtension {
    uint32_t data_size = 0;
    ByteRange data;   // the children, relative to the start of the payload (clamped to the payload)
};

// The payload of the object (behind its 24 header bytes); nullopt if shorter than 22 bytes.  `problems`: the reserved GUID is not ASF_Reserved_1,
// reserved field 2 is not 6, the data size does not match the object size.
std::optional<AsfHeaderExtension> parse_asf_header_extension(std::span<const std::byte> payload, std::vector<std::string>* problems = nullptr);
// The same from the first 22 bytes of the payload only (`fixed`, at least 22 bytes) and the size of the whole payload: a reader need not read a payload
// of any size for them.
std::optional<AsfHeaderExtension> parse_asf_header_extension(std::span<const std::byte> fixed, uint64_t payload_size, std::vector<std::string>* problems = nullptr);

// ---- Language List Object (4.6)

// The payload of the object: a count (WORD), then per language a length in bytes (BYTE) and the id as UTF-16LE (RFC 1766, "en-US"); returned as UTF-8
// without the terminating NUL.  A record that does not fit ends the list (a problem); records beyond the count are not read.
// The language ids are charged to `budget.memory` before they are allocated (Failure(LimitExceeded)).
std::vector<std::string> parse_asf_language_list(std::span<const std::byte> payload, Budget& budget, std::vector<std::string>* problems = nullptr);

// ---- Data Object (5.1)

inline constexpr uint64_t kAsfDataHeader = 50;   // GUID, size, File ID, total data packets, reserved

struct AsfDataHeader {
    AsfGuid file_id{};
    uint64_t total_packets = 0;
    uint16_t reserved = 0;
};

// The 26 bytes behind the object header; nullopt if shorter.  `problems`: reserved is not 0x0101.
std::optional<AsfDataHeader> parse_asf_data_header(std::span<const std::byte> payload, std::vector<std::string>* problems = nullptr);

}  // namespace ag4
