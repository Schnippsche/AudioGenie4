// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Saves through the C API in files whose tags stand around the audio (Monkey's Audio, WavPack, raw AAC): the calls of the vectors of
// tools/check/around_audio_reference.py (tests/data/around_audio/vectors.txt, checked against mutagen by its selftest) and what their tests share.
#include "catch2/catch_amalgamated.hpp"

#include "support/picture_checks.hpp"
#include "support/tempdir.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace tagsave {

using Bytes = std::vector<std::byte>;

struct Handle {
    ag4_file* file = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { ag4_close(file); }
};

struct TagFile {
    testsupport::TempDir dir;
    std::filesystem::path local;
    Handle h;
    TagFile(const Bytes& bytes, const std::string& name) : local(dir.path() / name) {
        testsupport::write_file(local, bytes);
        REQUIRE(ag4_open(testsupport::utf8(local).c_str(), nullptr, &h.file, nullptr) == AG4_OK);
    }
    Bytes contents() const { return testsupport::read_file(local); }
};

inline int64_t tag_of(const Handle& h, const std::vector<int32_t>& types) {
    int32_t n = 0;
    REQUIRE(ag4_list_tags(h.file, nullptr, 0, &n, nullptr) == AG4_OK);
    std::vector<int64_t> ids(static_cast<size_t>(n));
    if (n > 0) REQUIRE(ag4_list_tags(h.file, ids.data(), n, &n, nullptr) == AG4_OK);
    for (const int64_t id : ids) {
        ag4_tag_info info{};
        info.struct_size = sizeof info;
        REQUIRE(ag4_get_tag_info(h.file, id, &info, nullptr) == AG4_OK);
        if (std::find(types.begin(), types.end(), info.type) != types.end()) return id;
    }
    return 0;
}

inline int64_t ape_of(const Handle& h) { return tag_of(h, {AG4_TAG_APE1, AG4_TAG_APE2}); }
// The APE tag at the start or at the end of the file, 0 without one.
inline int64_t ape_at(const Handle& h, int32_t position) {
    int32_t n = 0;
    REQUIRE(ag4_list_tags(h.file, nullptr, 0, &n, nullptr) == AG4_OK);
    std::vector<int64_t> ids(static_cast<size_t>(n));
    if (n > 0) REQUIRE(ag4_list_tags(h.file, ids.data(), n, &n, nullptr) == AG4_OK);
    for (const int64_t id : ids) {
        ag4_tag_info info{};
        info.struct_size = sizeof info;
        REQUIRE(ag4_get_tag_info(h.file, id, &info, nullptr) == AG4_OK);
        if ((info.type == AG4_TAG_APE1 || info.type == AG4_TAG_APE2) && info.position == position) return id;
    }
    return 0;
}
inline int64_t id3v2_of(const Handle& h) { return tag_of(h, {AG4_TAG_ID3V2_2, AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4}); }

inline std::string message_of(ag4_error* e) {
    int32_t needed = 0;
    REQUIRE(ag4_error_message(e, nullptr, 0, &needed) == AG4_OK);
    std::string out(static_cast<size_t>(needed), '\0');
    REQUIRE(ag4_error_message(e, out.data(), needed, &needed) == AG4_OK);
    ag4_error_free(e);
    while (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

inline ag4_status save(const Handle& h, int32_t strategy = 0, ag4_save_report* report = nullptr) {
    ag4_config* config = nullptr;
    ag4_call_options options{};
    options.struct_size = sizeof options;
    if (strategy != 0) {
        REQUIRE(ag4_config_create(&config, nullptr) == AG4_OK);
        REQUIRE(ag4_config_set_int(config, AG4_OPT_WRITE, strategy, nullptr) == AG4_OK);
        options.config = config;
    }
    const ag4_status st = ag4_save_changes(h.file, strategy != 0 ? &options : nullptr, report, nullptr);
    ag4_config_free(config);
    return st;
}

inline std::string messages(const Handle& h) {
    int32_t needed = 0;
    ag4_get_save_messages(h.file, nullptr, 0, &needed, nullptr);
    std::string out(static_cast<size_t>(std::max(needed, 1)), '\0');
    if (needed > 0) REQUIRE(ag4_get_save_messages(h.file, out.data(), needed, &needed, nullptr) == AG4_OK);
    return out;
}

inline std::string tag_field(const Handle& h, int64_t tag, int32_t field) {
    std::array<char, 256> buf{};
    int32_t needed = 0;
    const ag4_status st = ag4_get_tag_field(h.file, tag, field, buf.data(), static_cast<int32_t>(buf.size()), &needed, nullptr);
    return st == AG4_OK ? std::string(buf.data()) : "<" + std::string(ag4_status_name(st)) + ">";
}

inline Bytes cat(const Bytes& a, const Bytes& b) {
    Bytes out = a;
    out.insert(out.end(), b.begin(), b.end());
    return out;
}

// A new APE v2 tag as the library writes it: with a header (the footer-only tag of the picture checks, with the header flags, behind its header).
inline Bytes new_ape_tag(const Bytes& item) {
    Bytes tag = pictest::ape_tag_of({item});
    Bytes header(tag.end() - 32, tag.end());
    header[23] = std::byte{0xA0};           // contains a header, this is the header
    tag[tag.size() - 32 + 23] = std::byte{0x80};   // contains a header
    return cat(header, tag);
}

// ---- the vectors

struct Vector {
    std::string name, kind, calls, result;
    Bytes input;
};

inline Bytes from_hex(const std::string& s) {
    Bytes out;
    for (size_t i = 0; i + 1 < s.size(); i += 2) out.push_back(static_cast<std::byte>(std::stoul(s.substr(i, 2), nullptr, 16)));
    return out;
}

inline std::string from_percent(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%') {
            out.push_back(static_cast<char>(std::stoul(s.substr(i + 1, 2), nullptr, 16)));
            i += 2;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

inline std::vector<std::string> split(const std::string& s, char at) {
    std::vector<std::string> out(1);
    for (const char c : s) {
        if (c == at) out.emplace_back();
        else out.back().push_back(c);
    }
    return out;
}

inline std::vector<Vector> load_vectors() {
    std::ifstream in(std::string(AG4_TEST_DATA_DIR) + "/around_audio/vectors.txt", std::ios::binary);
    std::vector<Vector> out;
    for (std::string line; std::getline(in, line);) {
        const std::vector<std::string> p = split(line, ' ');
        REQUIRE(p.size() == 5);
        out.push_back({p[0], p[1], p[3], p[4], from_hex(p[2])});
    }
    return out;
}

inline int32_t field_number(const std::string& name) {
    static const std::map<std::string, int32_t> kFields = {
        {"Title", AG4_FIELD_TITLE}, {"Artist", AG4_FIELD_ARTIST}, {"Album", AG4_FIELD_ALBUM}, {"AlbumArtist", AG4_FIELD_ALBUM_ARTIST}, {"Genre", AG4_FIELD_GENRE},
        {"Year", AG4_FIELD_YEAR}, {"Date", AG4_FIELD_DATE}, {"Track", AG4_FIELD_TRACK}, {"TrackTotal", AG4_FIELD_TRACK_TOTAL}, {"DiscTotal", AG4_FIELD_DISC_TOTAL},
        {"Lyrics", AG4_FIELD_LYRICS}, {"Encoder", AG4_FIELD_ENCODER}, {"Rating", AG4_FIELD_RATING}};
    return kFields.at(name);
}

// The calls of a vector and the save: the first status that is not OK.
inline ag4_status run_calls(const Handle& h, const std::string& calls) {
    std::map<std::string, int64_t> added;
    const auto id_of = [&](const std::string& tag) {
        if (const auto it = added.find(tag); it != added.end()) return it->second;
        return tag == "APE" ? ape_at(h, AG4_TAG_POSITION_END) : tag == "APE_START" ? ape_at(h, AG4_TAG_POSITION_START) : tag == "ID3V1" ? tag_of(h, {AG4_TAG_ID3V1}) : id3v2_of(h);
    };
    for (const std::string& call : split(calls, ';')) {
        const std::vector<std::string> c = split(call, ':');
        ag4_status st = AG4_OK;
        if (c[0] == "remove") {
            st = ag4_remove_tag(h.file, id_of(c[1]), nullptr);
        } else if (c[0] == "add") {
            int64_t id = 0;
            const int32_t type = c[1] == "APE"       ? AG4_TAG_APE2
                                 : c[1] == "APE1"    ? AG4_TAG_APE1
                                 : c[1] == "ID3V1"   ? AG4_TAG_ID3V1
                                 : c[1] == "ID3V2_3" ? AG4_TAG_ID3V2_3
                                                     : AG4_TAG_ID3V2_4;
            st = ag4_add_tag(h.file, type, &id, nullptr);
            added[c[1] == "APE1" ? "APE" : c[1]] = id;   // a file has one APE tag: the calls name it "APE", whatever its version
        } else if (c[0] == "tag_field") {
            st = c[3] == "-" ? ag4_remove_tag_field(h.file, id_of(c[1]), field_number(c[2]), nullptr)
                             : ag4_set_tag_field(h.file, id_of(c[1]), field_number(c[2]), from_percent(c[3]).c_str(), nullptr);
        } else if (c[0] == "item") {
            st = ag4_set_item_text(h.file, id_of(c[1]), from_percent(c[2]).c_str(), nullptr, nullptr, from_percent(c[3]).c_str(), nullptr, nullptr);
        } else {
            REQUIRE(c[0] == "field");
            st = c[2] == "-" ? ag4_remove_field(h.file, field_number(c[1]), nullptr) : ag4_set_field(h.file, field_number(c[1]), from_percent(c[2]).c_str(), nullptr);
        }
        if (st != AG4_OK) return st;
    }
    return save(h);
}

// The name of the constant, as the vectors have it.
inline std::string constant_name(ag4_status st) {
    switch (st) {
        case AG4_OK:
        case AG4_OK_WITH_WARNINGS: return "AG4_OK";   // for example a Lyrics3 tag that stays without the ID3v1 tag behind it
        case AG4_UNSUPPORTED: return "AG4_UNSUPPORTED";
        case AG4_INVALID_ARGUMENT: return "AG4_INVALID_ARGUMENT";
        case AG4_VALUE_TOO_LARGE: return "AG4_VALUE_TOO_LARGE";
        case AG4_VALUE_NOT_REPRESENTABLE: return "AG4_VALUE_NOT_REPRESENTABLE";
        default: return ag4_status_name(st);
    }
}

// The vectors that `wanted` takes: every saved file is the file of the reference, every refusal leaves the input.
inline void check_vectors(const std::function<bool(const Vector&)>& wanted, size_t at_least) {
    static const std::map<std::string, std::string> kNames = {{"ape", "song.ape"}, {"wavpack", "song.wv"}, {"adts", "song.aac"}, {"adif", "song.aac"}, {"mpeg", "song.mp3"},
                                                            {"flac", "song.flac"}, {"wav", "song.wav"}, {"aiff", "song.aiff"}, {"mp4", "song.m4a"}, {"tta", "song.tta"},
                                                            {"musepack", "song.mpc"}, {"musepack7", "song.mpc"}};
    size_t run = 0;
    for (const Vector& v : load_vectors()) {
        if (!wanted(v)) continue;
        INFO(v.name << " " << v.calls);
        ++run;
        const TagFile s(v.input, kNames.at(v.kind));
        const ag4_status st = run_calls(s.h, v.calls);
        const bool refused = v.result.rfind("AG4_", 0) == 0;
        CHECK(constant_name(st) == (refused ? v.result : "AG4_OK"));
        CHECK(s.contents() == (refused ? v.input : from_hex(v.result)));
    }
    CHECK(run >= at_least);
}

// The general fields (ag4_set_field, ag4_remove_field) among the calls.
inline bool has_general_field(const Vector& v) { return v.calls.find("field:") == 0 || v.calls.find(";field:") != std::string::npos; }

}  // namespace tagsave
