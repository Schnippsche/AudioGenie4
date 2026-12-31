// SPDX-License-Identifier: LGPL-2.1-or-later
// Prints the model of MPEG audio files as one JSON line per file, for the comparisons with FFmpeg and with
// the Python definition (tools/check/mpeg_reference.py).  Integers only, no floats.  Reads only; the files are opened read-only.
//
// Usage: ag4_mpeg_dump [--exact] [--ranges] [--tags] --list <file with one UTF-8 path per line>
//        ag4_mpeg_dump [--exact] [--ranges] [--tags] <path> ...            (ASCII paths)
//   --exact   sets ExactFrameScan (every frame is counted)
//   --ranges  also computes the exact audio ranges (the walk of the digest)
//   --tags    also prints the tags with their items, the pictures and the general fields
//   --digest  also prints the audio digest (MD5, SHA-256, XXH3-128) of the exact audio ranges

#include "abi/guard.hpp"
#include "formats/mpeg_reader.hpp"
#include "formats/probe.hpp"
#include "io/file_source.hpp"
#include "io/source.hpp"
#include "digest/digest.hpp"
#include "session/call_context.hpp"
#include "tags/fields.hpp"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace {

std::string json_string(const std::string& s) {
    std::string out = "\"";
    for (const char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (u < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\u%04x", u);
            out += buf;
        } else {
            out += c;
        }
    }
    return out + "\"";
}

std::string json_strings(const std::vector<std::string>& v) {
    std::string out = "[";
    for (size_t i = 0; i < v.size(); ++i) out += (i ? "," : "") + json_string(v[i]);
    return out + "]";
}

std::string json_range(const ag4::ByteRange& r) { return "[" + std::to_string(r.offset) + "," + std::to_string(r.length) + "]"; }

const char* kind_name(ag4::ItemKind k) {
    switch (k) {
        case ag4::ItemKind::Text: return "text";
        case ag4::ItemKind::Url: return "url";
        case ag4::ItemKind::Comment: return "comment";
        case ag4::ItemKind::Lyrics: return "lyrics";
        case ag4::ItemKind::Picture: return "picture";
        case ag4::ItemKind::Number: return "number";
        case ag4::ItemKind::Binary: return "binary";
        case ag4::ItemKind::Chapter: return "chapter";
        case ag4::ItemKind::Opaque: return "opaque";
    }
    return "?";
}

std::string json_item(const ag4::Item& i) {
    std::string s = "{\"key\":" + json_string(i.key) + ",\"kind\":\"" + kind_name(i.kind) + "\",\"raw\":" + json_range(i.raw);
    if (!i.description.empty()) s += ",\"description\":" + json_string(i.description);
    if (!i.language.empty()) s += ",\"language\":" + json_string(i.language);
    if (!i.mime.empty()) s += ",\"mime\":" + json_string(i.mime);
    if (!i.texts.empty()) s += ",\"texts\":" + json_strings(i.texts);
    if (!i.numbers.empty()) {
        s += ",\"numbers\":[";
        for (size_t k = 0; k < i.numbers.size(); ++k) s += (k ? "," : "") + std::to_string(i.numbers[k]);
        s += "]";
    }
    if (i.payload) s += ",\"payload\":" + json_range(*i.payload) + ",\"value_size\":" + std::to_string(i.value_size);
    if (!i.children.empty()) {
        s += ",\"children\":[";
        for (size_t k = 0; k < i.children.size(); ++k) s += (k ? "," : "") + json_item(i.children[k]);
        s += "]";
    }
    return s + "}";
}

std::string json_tags(const ag4::FileModel& m) {
    std::string s = ",\"tags\":[";
    for (size_t t = 0; t < m.tags.size(); ++t) {
        const ag4::TagInstance& tag = m.tags[t];
        s += (t ? "," : "") + std::string("{\"type\":") + std::to_string(static_cast<int>(tag.type)) +
             ",\"position\":" + std::to_string(static_cast<int>(tag.position)) + ",\"range\":" + json_range(tag.range) +
             ",\"version\":[" + std::to_string(tag.version_major) + "," + std::to_string(tag.version_minor) + "]" +
             ",\"damaged\":" + (tag.damaged ? "true" : "false") + ",\"items\":[";
        for (size_t i = 0; i < tag.items.size(); ++i) s += (i ? "," : "") + json_item(tag.items[i]);
        s += "]}";
    }
    s += "],\"pictures\":[";
    for (size_t p = 0; p < m.pictures.size(); ++p) {
        const ag4::PictureInfo& pic = m.pictures[p];
        s += (p ? "," : "") + std::string("{\"tag\":") + std::to_string(pic.tag_index) + ",\"type\":" + std::to_string(static_cast<int>(pic.type)) +
             ",\"mime\":" + json_string(pic.mime) + ",\"description\":" + json_string(pic.description) + ",\"data\":" + json_range(pic.data) +
             ",\"size\":" + std::to_string(pic.size) + ",\"linked\":" + (pic.linked ? "true" : "false") + "}";
    }
    s += "],\"fields\":{";
    static const std::pair<const char*, ag4::Field> kFields[] = {
        {"title", ag4::Field::Title}, {"artist", ag4::Field::Artist}, {"album", ag4::Field::Album}, {"album_artist", ag4::Field::AlbumArtist},
        {"composer", ag4::Field::Composer}, {"genre", ag4::Field::Genre}, {"year", ag4::Field::Year}, {"date", ag4::Field::Date},
        {"track", ag4::Field::Track}, {"track_total", ag4::Field::TrackTotal}, {"disc", ag4::Field::Disc}, {"disc_total", ag4::Field::DiscTotal},
        {"comment", ag4::Field::Comment}, {"lyrics", ag4::Field::Lyrics}, {"copyright", ag4::Field::Copyright}, {"encoder", ag4::Field::Encoder},
        {"bpm", ag4::Field::Bpm}, {"isrc", ag4::Field::Isrc}, {"compilation", ag4::Field::Compilation}, {"rating", ag4::Field::Rating},
        {"replaygain_track", ag4::Field::ReplayGainTrack}, {"replaygain_album", ag4::Field::ReplayGainAlbum}};
    bool first = true;
    for (const auto& [name, field] : kFields) {
        const std::vector<std::string> v = ag4::field_values(m, field);
        if (v.empty()) continue;
        s += (first ? "" : ",") + json_string(name) + ":" + json_strings(v);
        first = false;
    }
    return s + "}";
}

const char* state_name(ag4::Understanding u) {
    switch (u) {
        case ag4::Understanding::Understood: return "understood";
        case ag4::Understanding::Opaque: return "opaque";
        case ag4::Understanding::Damaged: return "damaged";
    }
    return "?";
}

std::string hex(const std::vector<std::byte>& v) {
    std::string s;
    char buf[3];
    for (std::byte x : v) {
        std::snprintf(buf, sizeof buf, "%02x", static_cast<unsigned>(x));
        s += buf;
    }
    return s;
}

void dump(const std::string& path, bool exact_scan, bool with_ranges, bool with_tags, bool with_digest) {
    std::string line = "{\"path\":" + json_string(path);
    try {
        const auto file = ag4::FileSource::open(path);
        ag4::CountingSource counting(*file);
        ag4::ReaderOptions options;
        options.exact_frame_scan = exact_scan;
        options.extension_hint = ag4::extension_of(path);
        const auto started = std::chrono::steady_clock::now();
        const ag4::FileModel m = ag4::read_mpeg_audio(counting, options);
        const auto micros = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - started).count();
        const uint64_t reads = counting.calls();
        const auto& a = m.audio;
        line += ",\"size\":" + std::to_string(file->size());
        line += ",\"version\":" + std::to_string(m.format.version) + ",\"layer\":" + std::to_string(m.format.layer);
        line += ",\"sample_rate\":" + std::to_string(a.sample_rate) + ",\"channels\":" + std::to_string(a.channels);
        line += ",\"samples\":" + std::to_string(a.samples) + ",\"samples_exact\":" + (a.samples_exact ? "true" : "false");
        line += ",\"bitrate_nominal\":" + std::to_string(a.bitrate_nominal) + ",\"bitrate_average\":" + std::to_string(a.bitrate_average);
        line += ",\"vbr\":" + std::string(a.vbr ? "true" : "false");
        line += ",\"delay\":" + std::to_string(a.encoder_delay) + ",\"padding\":" + std::to_string(a.encoder_padding);
        line += ",\"reads\":" + std::to_string(reads) + ",\"micros\":" + std::to_string(micros);
        ag4::AudioRanges r = m.audio_ranges;
        if (with_ranges || with_digest) r = ag4::compute_audio_ranges(*file, m, options.limits);
        if (with_digest) {
            ag4::CallContext context(nullptr);
            line += ",\"md5\":\"" + hex(ag4::hash_ranges(*file, r.ranges, ag4::DigestAlgorithm::Md5, 1024 * 1024, context)) + "\"";
            line += ",\"sha256\":\"" + hex(ag4::hash_ranges(*file, r.ranges, ag4::DigestAlgorithm::Sha256, 1024 * 1024, context)) + "\"";
            line += ",\"xxh3\":\"" + hex(ag4::hash_ranges(*file, r.ranges, ag4::DigestAlgorithm::XxHash3_128, 1024 * 1024, context)) + "\"";
        }
        line += ",\"ranges_exact\":" + std::string(r.exact ? "true" : "false") + ",\"ranges\":[";
        for (size_t i = 0; i < r.ranges.size(); ++i)
            line += (i ? "," : "") + std::string("[") + std::to_string(r.ranges[i].offset) + "," + std::to_string(r.ranges[i].length) + "]";
        line += "],\"layout\":[";
        for (size_t i = 0; i < m.layout.children.size(); ++i) {
            const auto& n = m.layout.children[i];
            line += (i ? "," : "") + std::string("[") + json_string(n.name) + "," + std::to_string(n.range.offset) + "," +
                    std::to_string(n.range.length) + "," + json_string(state_name(n.state)) + "]";
        }
        line += "]";
        if (with_tags) line += json_tags(m);
        line += ",\"diagnostics\":[";
        for (size_t i = 0; i < m.diagnostics.entries().size(); ++i)
            line += (i ? "," : "") + json_string(m.diagnostics.entries()[i].text);
        line += "]}";
    } catch (const ag4::Failure& f) {
        line += ",\"status\":" + std::to_string(f.status()) + ",\"error\":" + json_string(f.what()) + "}";
    } catch (const std::exception& e) {
        line += ",\"status\":-900,\"error\":" + json_string(e.what()) + "}";
    }
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fputc('\n', stdout);
}

}  // namespace

int main(int argc, char** argv) {
    bool exact = false;
    bool ranges = false;
    bool tags = false;
    bool digest = false;
    std::vector<std::string> paths;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--exact") {
            exact = true;
        } else if (a == "--ranges") {
            ranges = true;
        } else if (a == "--tags") {
            tags = true;
        } else if (a == "--digest") {
            digest = true;
        } else if (a == "--list" && i + 1 < argc) {
            std::ifstream in(argv[++i], std::ios::binary);
            std::string p;
            while (std::getline(in, p)) {
                if (!p.empty() && p.back() == '\r') p.pop_back();
                if (!p.empty()) paths.push_back(p);
            }
        } else {
            paths.push_back(a);
        }
    }
    if (paths.empty()) {
        std::fprintf(stderr, "usage: ag4_mpeg_dump [--exact] [--ranges] [--tags] [--digest] --list <file> | <path> ...\n");
        return 2;
    }
    for (const std::string& p : paths) dump(p, exact, ranges, tags, digest);
    return 0;
}
