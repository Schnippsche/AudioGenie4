// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Helpers of the M4 WAV write tests: WAV files built with the riff builder, opened in memory through the C API (the model is the one a handle holds),
// and a chunk parser written here from RIFF 1.0 ("Chunks") and EBU Tech 3306 (ds64) that shares nothing with src/.

#include "support/riff_builder.hpp"
#include "support/write_checks.hpp"

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace wavwrite {

using writecheck::Bytes;
using writecheck::apply_plan;
namespace rb = testsupport::riffb;

struct Wav {
    testsupport::MemoryStream stream;
    ag4_io io{};
    ag4_file* file = nullptr;
    explicit Wav(Bytes data) {
        stream.data = std::move(data);
        io = testsupport::memory_io(stream, "wav");
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.io = &io;
        if (ag4_open(nullptr, &o, &file, nullptr) != AG4_OK) throw ag4::Failure(AG4_INTERNAL, "the test file does not open");
    }
    ~Wav() { ag4_close(file); }
    Wav(const Wav&) = delete;
    Wav& operator=(const Wav&) = delete;
    const ag4::FileModel& model() const { return file->model; }
    const Bytes& bytes() const { return stream.data; }
    ag4::MemorySource source() const { return ag4::MemorySource(stream.data); }
    const ag4::TagInstance* first(ag4::TagType t) const {
        for (const ag4::TagInstance& x : model().tags)
            if (x.type == t) return &x;
        return nullptr;
    }
    const ag4::TagInstance* info_tag() const { return first(ag4::TagType::RiffInfo); }
    const ag4::TagInstance* id3_tag() const { return first(ag4::TagType::Id3v2InContainer); }
};

struct ParsedChunk {
    std::string id;
    uint64_t offset = 0;   // of the header
    uint64_t size = 0;     // the declared size (for RF64/BW64 data: the ds64 value when the field is -1)
    bool padded = false;   // a pad byte follows (odd size and room for it)
};

struct Form {
    std::string id;        // RIFF, RIFX, RF64, BW64
    uint64_t size = 0;     // the declared form size (ds64 riffSize when the field is -1)
    uint32_t size32 = 0;
    std::vector<ParsedChunk> chunks;
};

inline uint64_t rd(const Bytes& f, uint64_t at, int n, bool big) {
    if (at + static_cast<uint64_t>(n) > f.size()) throw std::runtime_error("read past the end of the file");
    uint64_t v = 0;
    for (int i = 0; i < n; ++i) {
        const uint64_t byte = static_cast<uint8_t>(f[static_cast<size_t>(at) + (big ? i : n - 1 - i)]);
        v = (v << 8) | byte;
    }
    return v;
}

// The form at `begin` and its chunks; throws when a chunk runs past the form or the form past the file.
inline Form parse_form(const Bytes& f, uint64_t begin = 0) {
    Form form;
    form.id.assign(reinterpret_cast<const char*>(f.data()) + begin, 4);
    const bool big = form.id == "RIFX";
    form.size32 = static_cast<uint32_t>(rd(f, begin + 4, 4, big));
    uint64_t ds64_riff = 0, ds64_data = 0;
    const bool sixty_four = form.id == "RF64" || form.id == "BW64";
    if (sixty_four) {
        ds64_riff = rd(f, begin + 20, 8, false);
        ds64_data = rd(f, begin + 28, 8, false);
    }
    form.size = sixty_four && form.size32 == 0xFFFFFFFFu ? ds64_riff : form.size32;
    const uint64_t end = begin + 8 + form.size;
    if (end > f.size()) throw std::runtime_error("the form runs past the end of the file");
    for (uint64_t at = begin + 12; at + 8 <= end;) {
        ParsedChunk c;
        c.id.assign(reinterpret_cast<const char*>(f.data()) + at, 4);
        c.offset = at;
        const uint64_t declared = rd(f, at + 4, 4, big);
        c.size = sixty_four && c.id == "data" && declared == 0xFFFFFFFFu ? ds64_data : declared;
        if (at + 8 + c.size > end) throw std::runtime_error("the chunk " + c.id + " runs past the form");
        c.padded = (c.size & 1) != 0 && at + 8 + c.size < end;
        at += 8 + c.size + (c.padded ? 1 : 0);
        form.chunks.push_back(c);
    }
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

}  // namespace wavwrite
