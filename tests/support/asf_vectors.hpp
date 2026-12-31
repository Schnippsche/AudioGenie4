// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The vectors of writing ASF files, tests/data/asf_write/vectors.txt (its header explains the lines): written by tools/check/asf_write_reference.py --vectors,
// never by the library.
#include "support/ogg_vectors.hpp"

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace testsupport::asfv {

using Bytes = std::vector<std::byte>;
using testsupport::oggv::sha;

struct Case {
    std::string name, input, changes, result, sha256;
    int64_t padding = 0;
    bool rebuild = false;
    uint64_t length = 0;
};
struct Vectors {
    std::map<std::string, Bytes> inputs;
    std::vector<Case> cases;
};

inline std::vector<std::string> split(const std::string& s, char at) {
    std::vector<std::string> out(1);
    for (const char c : s) {
        if (c == at) out.emplace_back();
        else out.back().push_back(c);
    }
    return out;
}

inline const Vectors& vectors() {
    static const Vectors all = [] {
        Vectors v;
        std::ifstream in(std::string(AG4_TEST_DATA_DIR) + "/asf_write/vectors.txt", std::ios::binary);
        if (!in) throw std::runtime_error("tests/data/asf_write/vectors.txt is missing");
        for (std::string line; std::getline(in, line);) {
            if (line.empty() || line[0] == '#') continue;
            const std::vector<std::string> p = split(line, '\t');
            if (p.at(0) == "input") {
                v.inputs[p.at(1)] = testsupport::mp4v::unhex(p.at(2));
            } else {
                Case c{p.at(1), p.at(2), p.at(5), p.at(6), p.at(8), std::stoll(p.at(3)), p.at(4) == "1", 0};
                if (p.at(7) != "-") c.length = std::stoull(p.at(7));
                v.cases.push_back(c);
            }
        }
        return v;
    }();
    return all;
}

}  // namespace testsupport::asfv
