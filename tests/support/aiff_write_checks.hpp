// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Helpers of the M4 AIFF write tests: AIFF files built with the riff builder, opened in memory through the C API (the model is the one a handle holds),
// and a chunk parser written here from AIFF 1.3 ("File Structure", "Comments Chunk") that shares nothing with src/.

#include "support/riff_builder.hpp"
#include "support/write_checks.hpp"

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace aiffwrite {

using writecheck::Bytes;
using writecheck::apply_plan;
namespace rb = testsupport::riffb;

struct Aiff {
    testsupport::MemoryStream stream;
    ag4_io io{};
    ag4_file* file = nullptr;
    explicit Aiff(Bytes data) {
        stream.data = std::move(data);
        io = testsupport::memory_io(stream, "aiff");
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.io = &io;
        if (ag4_open(nullptr, &o, &file, nullptr) != AG4_OK) throw ag4::Failure(AG4_INTERNAL, "the test file does not open");
    }
    ~Aiff() { ag4_close(file); }
    Aiff(const Aiff&) = delete;
    Aiff& operator=(const Aiff&) = delete;
    const ag4::FileModel& model() const { return file->model; }
    const Bytes& bytes() const { return stream.data; }
    ag4::MemorySource source() const { return ag4::MemorySource(stream.data); }
    const ag4::TagInstance* first(ag4::TagType t) const {
        for (const ag4::TagInstance& x : model().tags)
            if (x.type == t) return &x;
        return nullptr;
    }
    const ag4::TagInstance* text_tag() const { return first(ag4::TagType::AiffText); }
    const ag4::TagInstance* id3_tag() const { return first(ag4::TagType::Id3v2InContainer); }
};

struct ParsedChunk {
    std::string id;
    uint64_t offset = 0;   // of the header
    uint64_t size = 0;     // the declared size, without the pad byte
    bool padded = false;   // a pad byte follows (an odd size and room for it)
};

struct Form {
    std::string type;      // AIFF, AIFC
    uint64_t size = 0;     // the declared size of the FORM
    std::vector<ParsedChunk> chunks;
};

inline uint64_t be32(const Bytes& f, uint64_t at) {
    if (at + 4 > f.size()) throw std::runtime_error("read past the end of the file");
    uint64_t v = 0;
    for (uint64_t i = 0; i < 4; ++i) v = (v << 8) | static_cast<uint8_t>(f[static_cast<size_t>(at + i)]);
    return v;
}

// The form at `begin` and its chunks; throws when a chunk runs past the form, the form past the file, or bytes that are no chunk are left at the end of the form.
inline Form parse_form(const Bytes& f, uint64_t begin = 0) {
    if (begin + 12 > f.size()) throw std::runtime_error("no room for the FORM header");
    if (std::string(reinterpret_cast<const char*>(f.data()) + begin, 4) != "FORM") throw std::runtime_error("no FORM");
    Form form;
    form.size = be32(f, begin + 4);
    form.type.assign(reinterpret_cast<const char*>(f.data()) + begin + 8, 4);
    const uint64_t end = begin + 8 + form.size;
    if (end > f.size()) throw std::runtime_error("the form runs past the end of the file");
    uint64_t at = begin + 12;
    while (at + 8 <= end) {
        ParsedChunk c;
        c.id.assign(reinterpret_cast<const char*>(f.data()) + at, 4);
        c.offset = at;
        c.size = be32(f, at + 4);
        if (at + 8 + c.size > end) throw std::runtime_error("the chunk " + c.id + " runs past the form");
        c.padded = (c.size & 1) != 0 && at + 8 + c.size < end;
        at += 8 + c.size + (c.padded ? 1 : 0);
        form.chunks.push_back(c);
    }
    if (at != end) throw std::runtime_error("bytes that are no chunk at the end of the form");
    return form;
}

inline Bytes payload(const Bytes& f, const ParsedChunk& c) {
    return Bytes(f.begin() + static_cast<std::ptrdiff_t>(c.offset + 8), f.begin() + static_cast<std::ptrdiff_t>(c.offset + 8 + c.size));
}

inline const ParsedChunk* find(const Form& form, const std::string& id) {
    for (const ParsedChunk& c : form.chunks)
        if (c.id == id) return &c;
    return nullptr;
}

// The IDs joined with `|`, for short checks.
inline std::string ids(const Form& form) {
    std::string out;
    for (const ParsedChunk& c : form.chunks) {
        if (!out.empty()) out += '|';
        out += c.id;
    }
    return out;
}

inline std::string as_text(const Bytes& b) { return std::string(reinterpret_cast<const char*>(b.data()), b.size()); }

// One comment of a Comments Chunk (AIFF 1.3): timeStamp (unsigned long), marker (short), count (unsigned short), text, a pad byte for an odd count.
struct ParsedComment {
    uint64_t time_stamp = 0;
    uint64_t marker = 0;
    std::string text;
};

// The comments of a COMT payload: numComments (unsigned short), then the comments.  Throws when a comment runs past the payload.
inline std::vector<ParsedComment> comments_of(const Bytes& p) {
    const auto u8 = [&](size_t at) -> uint64_t {
        if (at >= p.size()) throw std::runtime_error("the comment runs past the COMT chunk");
        return static_cast<uint8_t>(p[at]);
    };
    const uint64_t n = (u8(0) << 8) | u8(1);
    std::vector<ParsedComment> out;
    size_t at = 2;
    for (uint64_t i = 0; i < n; ++i) {
        ParsedComment c;
        c.time_stamp = (u8(at) << 24) | (u8(at + 1) << 16) | (u8(at + 2) << 8) | u8(at + 3);
        c.marker = (u8(at + 4) << 8) | u8(at + 5);
        const size_t count = static_cast<size_t>((u8(at + 6) << 8) | u8(at + 7));
        at += 8;
        for (size_t k = 0; k < count; ++k) c.text.push_back(static_cast<char>(u8(at + k)));
        at += count + (count & 1u);
        out.push_back(std::move(c));
    }
    return out;
}

}  // namespace aiffwrite
