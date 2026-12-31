// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The vectors of writing MP4 files, tests/data/mp4_write/vectors.txt and vectors_8b.txt (their headers explain the lines): written by tools/check/mp4_reference.py --vectors, never by
// the library.

#include "abi/guard.hpp"
#include "core/enums.hpp"
#include "support/mp4_builder.hpp"

#include <cstdlib>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace testsupport::mp4v {

using mp4b::Bytes;

struct Call {
    std::string op;                    // add, remove, field, set, set_bytes, append, replace, remove_item, add_picture (bytes: the image)
    int field = 0;
    size_t index = 0;
    std::string key;
    std::optional<std::string> text;   // field: nothing for a removal
    Bytes bytes;
    std::string language;              // step 8b: set
    int picture = 3;                   // step 8b: the type of add_picture
    std::string description;
};

struct FileCase {
    std::string name, input, path;
    int padding = 0, max_padding = 0;
    std::vector<Call> calls;
    Bytes ilst;                        // the new list; empty: none
    std::string result;                // in-place, rebuild or the status of a refusal
    uint64_t length = 0;
    std::string sha256;
    std::vector<std::string> messages;
};

struct IlstCase {
    std::string name;
    std::optional<Bytes> old;
    std::vector<Call> calls;
    std::string refusal;               // the status, else empty
    Bytes ilst;
    std::vector<std::string> messages;
};

struct SparseCase {
    std::string name;
    Bytes head;
    uint64_t zeros = 0;
    int padding = 0;
    std::vector<Call> calls;
    std::string mode;
    Bytes new_head;
};

struct Vectors {
    std::map<std::string, Bytes> inputs;
    std::vector<FileCase> files;
    std::vector<IlstCase> lists;
    std::vector<SparseCase> sparse;
};

inline Bytes unhex(const std::string& h) {
    const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    Bytes b;
    b.reserve(h.size() / 2);
    for (size_t i = 0; i + 1 < h.size(); i += 2) b.push_back(static_cast<std::byte>(digit(h[i]) * 16 + digit(h[i + 1])));
    return b;
}

inline std::vector<std::string> split(const std::string& s, char at) {
    std::vector<std::string> out(1);
    for (const char c : s)
        if (c == at) out.emplace_back();
        else out.back() += c;
    return out;
}

inline std::string unquote(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%') {
            out += static_cast<char>(std::strtoul(s.substr(i + 1, 2).c_str(), nullptr, 16));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

// `languages`: the form of vectors_8b.txt, set:<key>:<language|->:<value>
inline std::vector<Call> calls_of(const std::string& s, bool languages = false) {
    std::vector<Call> out;
    if (s == "-") return out;
    for (const std::string& part : split(s, ';')) {
        const std::vector<std::string> f = split(part, ':');
        Call c;
        c.op = f[0];
        if (c.op == "field") {
            c.field = std::stoi(f.at(1));
            if (f.at(2) != "-") c.text = unquote(f.at(2));
        } else if (c.op == "set") {
            c.key = unquote(f.at(1));
            if (languages && f.at(2) != "-") c.language = unquote(f.at(2));
            c.text = unquote(f.at(languages ? 3 : 2));
        } else if (c.op == "set_bytes") {
            c.key = unquote(f.at(1));
            c.bytes = unhex(f.at(2));
        } else if (c.op == "append" || c.op == "replace") {
            c.index = std::stoul(f.at(1));
            c.text = unquote(f.at(2));
        } else if (c.op == "remove_item") {
            c.index = std::stoul(f.at(1));
        } else if (c.op == "add_picture") {
            c.bytes = unhex(f.at(1));
            if (f.size() > 2) c.picture = std::stoi(f.at(2));
            if (f.size() > 3 && f.at(3) != "-") c.description = unquote(f.at(3));
        } else if (c.op != "add" && c.op != "remove") {
            throw std::runtime_error("an unknown call in the vectors: " + part);
        }
        out.push_back(std::move(c));
    }
    return out;
}

inline std::vector<std::string> messages_of(const std::string& s) { return s == "-" ? std::vector<std::string>{} : split(s, ','); }

inline const Vectors& vectors() {
    static const Vectors v = [] {
        Vectors r;
        std::ifstream in(std::string(AG4_TEST_DATA_DIR) + "/mp4_write/vectors.txt", std::ios::binary);
        if (!in) throw std::runtime_error("tests/data/mp4_write/vectors.txt is missing");
        std::string line;
        while (std::getline(in, line)) {
            if (line.empty() || line[0] == '#') continue;
            const std::vector<std::string> f = split(line, ' ');
            if (f[0] == "input") {
                r.inputs[f.at(1)] = unhex(f.at(2));
            } else if (f[0] == "case") {
                FileCase c;
                c.name = f.at(1);
                c.input = f.at(2);
                c.path = f.at(3);
                c.padding = std::stoi(f.at(4));
                c.max_padding = std::stoi(f.at(5));
                c.calls = calls_of(f.at(6));
                if (f.at(7) != "-") c.ilst = unhex(f.at(7));
                c.result = f.at(8);
                if (f.at(9) != "-") c.length = std::stoull(f.at(9));
                c.sha256 = f.at(10);
                c.messages = messages_of(f.at(11));
                r.files.push_back(std::move(c));
            } else if (f[0] == "ilst") {
                IlstCase c;
                c.name = f.at(1);
                if (f.at(2) != "-") c.old = unhex(f.at(2));
                c.calls = calls_of(f.at(3));
                if (f.at(4).starts_with("AG4_")) c.refusal = f.at(4);
                else if (f.at(4) != "-") c.ilst = unhex(f.at(4));
                c.messages = messages_of(f.at(5));
                r.lists.push_back(std::move(c));
            } else if (f[0] == "sparse") {
                SparseCase c;
                c.name = f.at(1);
                c.head = unhex(f.at(2));
                c.zeros = std::stoull(f.at(3));
                c.padding = std::stoi(f.at(4));
                c.calls = calls_of(f.at(5));
                c.mode = f.at(6);
                c.new_head = unhex(f.at(7));
                r.sparse.push_back(std::move(c));
            } else {
                throw std::runtime_error("an unknown line in the vectors: " + f[0]);
            }
        }
        return r;
    }();
    return v;
}

// ---- step 8b

inline ag4_status status_named(const std::string& name) {   // "": no refusal
    for (const auto& [text, status] : {std::pair{"", AG4_OK}, std::pair{"AG4_INVALID_ARGUMENT", AG4_INVALID_ARGUMENT}, std::pair{"AG4_UNSUPPORTED", AG4_UNSUPPORTED},
                                       std::pair{"AG4_VALUE_NOT_REPRESENTABLE", AG4_VALUE_NOT_REPRESENTABLE}, std::pair{"AG4_VALUE_TOO_LARGE", AG4_VALUE_TOO_LARGE},
                                       std::pair{"AG4_NOT_FOUND", AG4_NOT_FOUND}, std::pair{"AG4_LIMIT_EXCEEDED", AG4_LIMIT_EXCEEDED}})
        if (name == text) return status;
    throw std::runtime_error("a status the tests do not know: " + name);
}

struct TagCalls {
    std::string kind, where;           // udta, 3gpp, mdta, ilst; "new", or the path of the box that holds the tag and #<run>
    std::vector<Call> calls;
};
struct Rewrite8b {
    std::string place;                 // <start>-<end>, new:ilst, new:udta, new:meta
    Bytes box;                         // empty: the boxes go
};
struct FileCase8b {
    std::string name, input;
    int padding = 0, max_padding = 0;
    std::vector<TagCalls> tags;        // empty: a case of the layout alone
    std::vector<Rewrite8b> rewrites;
    std::string result;
    uint64_t length = 0;
    std::string sha256;
    std::vector<std::string> messages;
};
struct CodecCase8b {
    std::string kind, name;            // udta, 3gpp, mdta
    std::optional<Bytes> old, old_ilst;   // mdta: `keys` and `ilst`
    std::vector<Call> calls;
    std::string refusal;
    Bytes now, now_ilst;
    std::vector<std::string> messages;
};
struct Vectors8b {
    std::map<std::string, Bytes> inputs;
    std::vector<FileCase8b> files;
    std::vector<CodecCase8b> codec;
};

inline Vectors8b read_vectors_8b(const std::string& name) {
    Vectors8b r;
    std::ifstream in(std::string(AG4_TEST_DATA_DIR) + "/mp4_write/" + name, std::ios::binary);
    if (!in) throw std::runtime_error("tests/data/mp4_write/" + name + " is missing");
    const auto bytes = [](const std::string& s) { return s == "-" ? Bytes{} : unhex(s); };
    const auto maybe = [](const std::string& s) { return s == "-" ? std::nullopt : std::optional<Bytes>(unhex(s)); };
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        const std::vector<std::string> f = split(line, ' ');
        if (f[0] == "input") {
            r.inputs[f.at(1)] = unhex(f.at(2));
        } else if (f[0] == "case") {
            FileCase8b c;
            c.name = f.at(1);
            c.input = f.at(2);
            c.padding = std::stoi(f.at(3));
            c.max_padding = std::stoi(f.at(4));
            if (f.at(5) != "-")
                for (const std::string& part : split(f.at(5), '|')) {
                    const std::vector<std::string> t = split(part, ',');
                    c.tags.push_back(TagCalls{t.at(0), t.at(1), calls_of(t.at(2), true)});
                }
            if (f.at(6) != "-")
                for (const std::string& part : split(f.at(6), '|')) {
                    const std::vector<std::string> t = split(part, ',');
                    c.rewrites.push_back(Rewrite8b{t.at(0), bytes(t.at(2))});
                }
            c.result = f.at(7);
            if (f.at(8) != "-") c.length = std::stoull(f.at(8));
            c.sha256 = f.at(9);
            c.messages = messages_of(f.at(10));
            r.files.push_back(std::move(c));
        } else if (f[0] == "udta" || f[0] == "3gpp" || f[0] == "mdta") {
            const bool two = f[0] == "mdta";
            CodecCase8b c;
            c.kind = f[0];
            c.name = f.at(1);
            c.old = maybe(f.at(2));
            if (two) c.old_ilst = maybe(f.at(3));
            const size_t at = two ? 4 : 3;
            c.calls = calls_of(f.at(at), true);
            if (f.at(at + 1).starts_with("AG4_")) c.refusal = f.at(at + 1);
            else c.now = bytes(f.at(at + 1));
            if (two) c.now_ilst = bytes(f.at(at + 2));
            c.messages = messages_of(f.at(at + (two ? 3 : 2)));
            r.codec.push_back(std::move(c));
        } else {
            throw std::runtime_error("an unknown line in " + name + ": " + f[0]);
        }
    }
    return r;
}
inline const Vectors8b& vectors_8b() {
    static const Vectors8b v = read_vectors_8b("vectors_8b.txt");
    return v;
}
// Step 8c, the fragmented files: file cases alone.
inline const Vectors8b& vectors_8c() {
    static const Vectors8b v = read_vectors_8b("vectors_8c.txt");
    return v;
}

}  // namespace testsupport::mp4v
