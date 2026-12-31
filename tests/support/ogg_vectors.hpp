// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The vectors of writing Ogg files, tests/data/ogg_write/vectors.txt (its header explains the lines): written by tools/check/ogg_write_reference.py --vectors,
// never by the library; and the pages of a file for the tests that spoil them.
#include "digest/hashes.hpp"
#include "formats/ogg_page.hpp"
#include "io/source.hpp"
#include "support/mp4_vectors.hpp"

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <map>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace testsupport::oggv {

using namespace ag4;
using Bytes = std::vector<std::byte>;

struct Case {
    std::string name, input, result, sha256;
    int64_t room = 0;
    size_t title = 0;
    uint64_t length = 0;
};
// The changes of the metadata packets of a FLAC stream.
struct FlacCase {
    std::string name, input, changes, result, sha256;
    uint64_t length = 0;
};
struct Vectors {
    std::vector<FlacCase> flac;
    std::map<std::string, Bytes> inputs;
    std::vector<Case> cases;
};

inline const Vectors& vectors() {
    static const Vectors all = [] {
        Vectors v;
        std::ifstream in(std::string(AG4_TEST_DATA_DIR) + "/ogg_write/vectors.txt", std::ios::binary);
        if (!in) throw std::runtime_error("tests/data/ogg_write/vectors.txt is missing");
        for (std::string line; std::getline(in, line);) {
            std::istringstream s(line);
            std::string kind, name;
            s >> kind >> name;
            if (kind == "input") {
                std::string hex;
                s >> hex;
                v.inputs[name] = testsupport::mp4v::unhex(hex);
            } else if (kind == "flac") {
                FlacCase c;
                c.name = name;
                s >> c.input >> c.changes >> c.result >> c.length >> c.sha256;
                v.flac.push_back(c);
            } else if (kind == "case") {
                Case c;
                c.name = name;
                std::string length;
                s >> c.input >> c.room >> c.title >> c.result >> length >> c.sha256;
                if (length != "-") c.length = std::stoull(length);
                v.cases.push_back(c);
            }
        }
        return v;
    }();
    return all;
}

inline std::string sha(const Bytes& b) {
    Sha256 h;
    h.update(b);
    std::string hex = testsupport::mp4b::hex_of(h.finish());
    for (char& c : hex) c = c >= 'A' && c <= 'F' ? static_cast<char>(c - 'A' + 'a') : c;
    return hex;
}

// The pages of a file without damage.
inline std::vector<OggPage> pages_of(const Bytes& b) {
    const MemorySource src(b);
    std::vector<OggPage> out;
    for (uint64_t at = 0; at < b.size(); at = out.back().end()) {
        const OggPageRead r = read_ogg_page(src, at, b.size());
        if (r.fault != OggPageFault::None) throw std::runtime_error("a page of the file is damaged");
        out.push_back(r.page);
    }
    return out;
}

inline void put32le(Bytes& b, uint64_t at, uint32_t v) {
    for (size_t i = 0; i < 4; ++i) b.at(static_cast<size_t>(at) + i) = static_cast<std::byte>(v >> (8 * i) & 0xFF);
}
inline void seal(Bytes& b, const OggPage& p) {
    put32le(b, p.offset + 22, ogg_page_crc(std::span<const std::byte>(b).subspan(static_cast<size_t>(p.offset), p.page_size)));
}

}  // namespace testsupport::oggv
