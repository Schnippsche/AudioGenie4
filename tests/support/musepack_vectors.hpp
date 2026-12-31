// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The Musepack files of tools/check/musepack_reference.py (tests/data/musepack/vectors.txt): built from the digest docs/formats/musepack-sources.md, read by the reference, which its
// selftest checks against the Musepack tools, FFmpeg and mutagen.

#include "support/mp4_vectors.hpp"

#include <cstdint>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace testsupport::mpcb {

using Bytes = std::vector<std::byte>;

struct Vector {
    std::string name;
    Bytes file;
    std::string status;                          // "AG4_..." of a refusal, else empty
    std::map<std::string, std::string> values;   // the keys of the reference's docstring
    uint64_t number(const std::string& key) const { return std::stoull(values.at(key)); }
    const std::string& text(const std::string& key) const { return values.at(key); }
};

inline const std::vector<Vector>& vectors() {
    static const std::vector<Vector> all = [] {
        std::vector<Vector> out;
        std::ifstream in(std::string(AG4_TEST_DATA_DIR) + "/musepack/vectors.txt", std::ios::binary);
        for (std::string name, hex, text; in >> name >> hex >> text;) {
            Vector v{name, mp4v::unhex(hex), {}, {}};
            if (text.rfind("AG4_", 0) == 0) {
                v.status = text;
            } else {
                std::istringstream parts(text);
                for (std::string part; std::getline(parts, part, ';');) v.values[part.substr(0, part.find('='))] = part.substr(part.find('=') + 1);
            }
            out.push_back(std::move(v));
        }
        return out;
    }();
    return all;
}

inline const Vector& vector(const std::string& name) {
    for (const Vector& v : vectors())
        if (v.name == name) return v;
    throw std::runtime_error("no Musepack vector " + name);
}

inline const Bytes& file(const std::string& name) { return vector(name).file; }

}  // namespace testsupport::mpcb
