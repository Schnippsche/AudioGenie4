// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The calls of the C API that the changes of a vector of writing ASF files stand for (support/asf_vectors.hpp).
#include "session/file.hpp"
#include "support/asf_vectors.hpp"
#include "support/tag_save.hpp"

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace testsupport::asfv {

inline std::string repeated(const std::string& s) {   // x*500
    const size_t star = s.rfind('*');
    if (star == std::string::npos || star == 0 || s.find_first_not_of("0123456789", star + 1) != std::string::npos || star + 1 == s.size()) return s;
    std::string out;
    for (size_t n = std::stoul(s.substr(star + 1)); n > 0; --n) out += s.substr(0, star);
    return out;
}

inline Bytes image(const std::string& name) { return testsupport::read_file(std::filesystem::path(AG4_TEST_DATA_DIR) / "images" / name); }

// The calls of one case on an open file.
class Calls {
public:
    explicit Calls(const tagsave::Handle& h) : h_(h) {
        for (const char o : std::string("CEML"))
            for (const ag4::TagInstance& t : h.file->model.tags) {
                if (t.type != type_of(o) || tags_.contains(o)) continue;
                tags_[o] = static_cast<int64_t>(t.id);
                for (const ag4::Item& i : t.items) {
                    items_[o].push_back(static_cast<int64_t>(i.id));
                    if (i.key == "WM/Picture") pictures_[o].push_back(static_cast<int64_t>(i.id));
                }
            }
    }

    // The first status that is not OK.
    ag4_status run(const std::string& changes, std::string* message = nullptr) {
        for (const std::string& one : tagsave::split(changes, ';')) {
            ag4_error* e = nullptr;
            const ag4_status st = call(tagsave::split(one, '|'), &e);
            const std::string text = e != nullptr ? tagsave::message_of(e) : "";
            if (st == AG4_OK) continue;
            if (message != nullptr) *message = text;
            return st;
        }
        return AG4_OK;
    }

private:
    static ag4::TagType type_of(char o) {
        return o == 'C' ? ag4::TagType::AsfContent : o == 'E' ? ag4::TagType::AsfExtended : o == 'M' ? ag4::TagType::AsfMetadata : ag4::TagType::AsfMetadataLibrary;
    }
    int64_t tag(char o) {
        if (!tags_.contains(o)) {
            int64_t id = 0;
            const int32_t type = o == 'C' ? AG4_TAG_ASF_CONTENT : o == 'E' ? AG4_TAG_ASF_EXTENDED : o == 'M' ? AG4_TAG_ASF_METADATA : AG4_TAG_ASF_METADATA_LIBRARY;
            REQUIRE(ag4_add_tag(h_.file, type, &id, nullptr) == AG4_OK);
            tags_[o] = id;
        }
        return tags_[o];
    }
    static int32_t field(const std::string& name) {
        static const std::map<std::string, int32_t> kMore = {{"Composer", AG4_FIELD_COMPOSER}, {"Disc", AG4_FIELD_DISC}, {"Comment", AG4_FIELD_COMMENT}, {"Copyright", AG4_FIELD_COPYRIGHT},
                                                             {"Bpm", AG4_FIELD_BPM}, {"Isrc", AG4_FIELD_ISRC}, {"Compilation", AG4_FIELD_COMPILATION},
                                                             {"ReplayGainTrack", AG4_FIELD_REPLAYGAIN_TRACK}, {"ReplayGainAlbum", AG4_FIELD_REPLAYGAIN_ALBUM}};
        const auto it = kMore.find(name);
        return it != kMore.end() ? it->second : tagsave::field_number(name);
    }
    ag4_status call(const std::vector<std::string>& c, ag4_error** e) {
        const char o = c.at(1).at(0);
        ag4_file* f = h_.file;
        if (c[0] == "text") return ag4_set_item_text(f, tag(o), c.at(2).c_str(), nullptr, c.at(3).empty() ? nullptr : c[3].c_str(), repeated(c.at(4)).c_str(), nullptr, e);
        if (c[0] == "bytes") {
            const Bytes b = tagsave::from_hex(repeated(c.at(3)));
            return ag4_set_item_bytes(f, tag(o), c.at(2).c_str(), nullptr, reinterpret_cast<const uint8_t*>(b.data()), static_cast<int32_t>(b.size()), nullptr, e);
        }
        if (c[0] == "append") return ag4_append_item_text(f, items_[o].at(std::stoul(c.at(2))), repeated(c.at(3)).c_str(), e);
        if (c[0] == "replace") return ag4_replace_item_text(f, items_[o].at(std::stoul(c.at(2))), repeated(c.at(3)).c_str(), e);
        if (c[0] == "remove") return ag4_remove_item(f, items_[o].at(std::stoul(c.at(2))), e);
        if (c[0] == "field") return c.at(3).empty() ? ag4_remove_tag_field(f, tag(o), field(c.at(2)), e) : ag4_set_tag_field(f, tag(o), field(c.at(2)), repeated(c[3]).c_str(), e);
        if (c[0] == "pic") {
            Bytes b = image(c.at(4));
            b.resize(b.size() + std::stoul(c.at(5)));
            int64_t id = 0;
            const ag4_status st = ag4_add_picture(f, tag(o), std::stoi(c.at(2)), c.at(3).c_str(), reinterpret_cast<const uint8_t*>(b.data()), static_cast<int32_t>(b.size()), &id, e);
            if (st == AG4_OK) pictures_[o].push_back(id);
            return st;
        }
        if (c[0] == "rmpic") {
            std::vector<int64_t>& left = pictures_[o];
            const auto at = left.begin() + std::stol(c.at(2));
            const int64_t id = *at;
            left.erase(at);
            return ag4_remove_item(f, id, e);
        }
        REQUIRE(c[0] == "rmtag");
        const int64_t id = tags_.at(o);
        tags_.erase(o);
        return ag4_remove_tag(f, id, e);
    }

    const tagsave::Handle& h_;
    std::map<char, int64_t> tags_;
    std::map<char, std::vector<int64_t>> items_, pictures_;
};

}  // namespace testsupport::asfv
