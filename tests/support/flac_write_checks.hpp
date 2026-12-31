// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Helpers of the M4 FLAC write tests: FLAC files built with the FLAC builder, opened in memory through the C API (so that the model is the one a handle
// holds), and a parser of the block chain that is written here from RFC 9639 8.1 and shares nothing with src/.

#include "support/flac_builder.hpp"
#include "support/write_checks.hpp"

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace flacwrite {

using writecheck::Bytes;
using writecheck::apply_plan;
using writecheck::status_of;
namespace fb = testsupport::flacb;

// A FLAC stream of the builder: STREAMINFO of 100 frames' worth of 16-bit stereo samples (fixed parameters), `extra` blocks behind STREAMINFO, the frames.
inline Bytes flac_stream(const std::vector<fb::Block>& extra) {
    fb::StreamSpec spec;
    return fb::stream_of(fb::audio(spec), extra);
}

struct Flac {
    testsupport::MemoryStream stream;
    ag4_io io{};
    ag4_file* file = nullptr;
    explicit Flac(Bytes data) {
        stream.data = std::move(data);
        io = testsupport::memory_io(stream, "flac");
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.io = &io;
        if (ag4_open(nullptr, &o, &file, nullptr) != AG4_OK) throw ag4::Failure(AG4_INTERNAL, "the test file does not open");
    }
    ~Flac() { ag4_close(file); }
    Flac(const Flac&) = delete;
    Flac& operator=(const Flac&) = delete;
    const ag4::FileModel& model() const { return file->model; }
    const Bytes& bytes() const { return stream.data; }
    ag4::MemorySource source() const { return ag4::MemorySource(stream.data); }
    const ag4::TagInstance* vorbis_tag() const {
        for (const ag4::TagInstance& t : model().tags)
            if (t.type == ag4::TagType::VorbisComment) return &t;
        return nullptr;
    }
};

struct ChainBlock {
    uint8_t type = 0;
    bool last = false;
    uint64_t offset = 0;   // of the header
    uint64_t length = 0;   // of the payload
};

// The blocks of a stream that begins with "fLaC" at `begin`, and the offset of the first frame; throws if the chain is broken.
struct Chain {
    std::vector<ChainBlock> blocks;
    uint64_t audio_start = 0;
};

inline Chain parse_chain(const Bytes& file, uint64_t begin = 0) {
    Chain c;
    uint64_t at = begin + 4;
    for (;;) {
        if (at + 4 > file.size()) throw std::runtime_error("the chain runs past the end of the file");
        const size_t i = static_cast<size_t>(at);   // the file is in memory, so its offsets fit a size_t (x86 too)
        const uint8_t h = static_cast<uint8_t>(file[i]);
        const uint64_t len = (uint64_t(static_cast<uint8_t>(file[i + 1])) << 16) | (uint64_t(static_cast<uint8_t>(file[i + 2])) << 8) |
                             uint64_t(static_cast<uint8_t>(file[i + 3]));
        if (at + 4 + len > file.size()) throw std::runtime_error("a block runs past the end of the file");
        c.blocks.push_back(ChainBlock{static_cast<uint8_t>(h & 0x7F), (h & 0x80) != 0, at, len});
        at += 4 + len;
        if (h & 0x80) break;
    }
    c.audio_start = at;
    return c;
}

// Exactly one block has the flag, the final one; STREAMINFO is first.
inline bool chain_is_valid(const Chain& c) {
    if (c.blocks.empty() || c.blocks.front().type != 0) return false;
    for (size_t i = 0; i + 1 < c.blocks.size(); ++i)
        if (c.blocks[i].last) return false;
    return c.blocks.back().last;
}

// The bytes of the payload of the first block of `type`, or empty.
inline Bytes payload_of(const Bytes& file, const Chain& c, uint8_t type) {
    for (const ChainBlock& b : c.blocks)
        if (b.type == type) {
            const size_t from = static_cast<size_t>(b.offset) + 4;
            return Bytes(file.begin() + from, file.begin() + from + static_cast<size_t>(b.length));
        }
    return {};
}

}  // namespace flacwrite
