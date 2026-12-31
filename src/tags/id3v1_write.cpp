// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/id3v1_write.hpp"

#include "abi/guard.hpp"
#include "tags/fields_write.hpp"
#include "tags/genres.hpp"
#include "text/encoding.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <optional>
#include <string_view>

namespace ag4 {
namespace {

using Bytes = std::vector<std::byte>;

constexpr size_t kTag = 128, kEnhanced = 227;
constexpr size_t kTitleAt = 3, kArtistAt = 33, kAlbumAt = 63, kYearAt = 93, kCommentAt = 97, kV11Zero = 125, kTrackAt = 126, kGenreAt = 127;

std::string code_point_name(char32_t cp) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "U+%04X", static_cast<unsigned>(cp));
    return buf;
}

bool starts_with(std::span<const std::byte> b, std::string_view s) {
    return b.size() >= s.size() && std::equal(s.begin(), s.end(), b.begin(), [](char c, std::byte x) { return static_cast<unsigned char>(c) == static_cast<unsigned>(x); });
}

std::optional<unsigned> parse_number(std::string_view s) {
    if (s.empty() || s.size() > 3) return std::nullopt;
    unsigned v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc() || r.ptr != s.data() + s.size()) return std::nullopt;
    return v;
}

// The digits at the start of a track value: "5/12" gives "5", "05" gives "05".
std::string_view track_digits(std::string_view s) {
    size_t n = 0;
    while (n < s.size() && s[n] >= '0' && s[n] <= '9') ++n;
    return s.substr(0, n);
}

std::string_view trim_zeros(std::string_view d) {
    while (d.size() > 1 && d.front() == '0') d.remove_prefix(1);
    return d;
}

// The bytes of a field of `size` bytes from a UTF-8 text, NUL padded.  A character the target encoding cannot hold anywhere in the value (a NUL and invalid
// UTF-8 too) empties the field; else the text is cut at a character boundary (with a warning).
Bytes encode_field(const std::string& utf8, size_t size, const char* name, TextFallback fallback, std::vector<std::string>& warnings) {
    std::vector<char32_t> cps;
    try {
        cps = utf8_code_points(utf8, name);
    } catch (const Failure& f) {
        warnings.push_back(std::string("ID3v1 ") + name + ": " + f.what() + ": the field is empty");
        return Bytes(size, std::byte{0});
    }
    std::vector<Bytes> units;   // the bytes of each character
    for (const char32_t cp : cps) {
        Bytes one;
        if (fallback == TextFallback::Utf8Strict) {
            for (const char c : encode_utf8(cp)) one.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
        } else if (const std::optional<uint8_t> b = encode_single_byte(cp, fallback)) {
            one.push_back(static_cast<std::byte>(*b));
        } else {
            warnings.push_back(std::string("ID3v1 ") + name + ": the character " + code_point_name(cp) + " is not in " + text_fallback_name(fallback) +
                               ": the field is empty");
            return Bytes(size, std::byte{0});
        }
        units.push_back(std::move(one));
    }
    Bytes out;
    bool cut = false;
    for (const Bytes& u : units) {
        if (out.size() + u.size() > size) {
            cut = true;
            break;
        }
        out.insert(out.end(), u.begin(), u.end());
    }
    if (cut) warnings.push_back(std::string("ID3v1 ") + name + ": the value was cut to " + std::to_string(size) + " bytes");
    out.resize(size, std::byte{0});
    return out;
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::optional<unsigned> genre_index(const std::string& name) {
    const std::string want = lower(name);
    for (unsigned i = 0; i < kGenreCount; ++i)
        if (lower(std::string(genre_name(i))) == want) return i;
    return std::nullopt;
}

// Does the enhanced field (60 bytes) hold a continuation?  As the reader sees it: text up to the first NUL, trailing blanks removed.
bool has_continuation(std::span<const std::byte> field) {
    size_t n = 0;
    while (n < field.size() && field[n] != std::byte{0}) ++n;
    while (n > 0 && field[n - 1] == std::byte{' '}) --n;
    return n > 0;
}

struct TextEdit {
    bool set = false;
    std::string utf8;
    const char* name = "";
};

}  // namespace

Id3v1Built build_id3v1(const TagInstance& old_tag, std::span<const std::byte> old_bytes, const EditSet& edits, TextFallback fallback) {
    static_cast<void>(old_tag);   // the bytes are the source
    Id3v1Built built;
    std::vector<std::string>& warn = built.warnings;

    // the old tag
    std::span<const std::byte> plus;
    std::span<const std::byte> v1;
    if (old_bytes.size() == kTag) {
        v1 = old_bytes;
    } else if (old_bytes.size() == kTag + kEnhanced && starts_with(old_bytes, "TAG+")) {
        plus = old_bytes.first(kEnhanced);
        v1 = old_bytes.last(kTag);
    }
    if (v1.empty() || !starts_with(v1, "TAG")) {
        plus = {};
        built.bytes.fill(std::byte{0});
        built.bytes[0] = std::byte{'T'};
        built.bytes[1] = std::byte{'A'};
        built.bytes[2] = std::byte{'G'};
        built.bytes[kGenreAt] = std::byte{255};
    } else {
        std::copy(v1.begin(), v1.end(), built.bytes.begin());
    }
    const bool old_v11 = built.bytes[kV11Zero] == std::byte{0} && built.bytes[kTrackAt] != std::byte{0};

    // the edits
    TextEdit title, artist, album, year, comment;
    std::optional<unsigned> track;   // 0 = no track
    std::optional<unsigned> genre;
    for (const FieldEdit& e : edits.edits()) {
        if (!id3v1_field(e.field)) continue;   // no slot in ID3v1
        const char* name = field_name(e.field);
        const std::string value = e.value ? *e.value : std::string();
        switch (e.field) {
            case Field::Title: title = {true, value, name}; break;
            case Field::Artist: artist = {true, value, name}; break;
            case Field::Album: album = {true, value, name}; break;
            case Field::Comment: comment = {true, value, name}; break;
            case Field::Year:
            case Field::Date: {
                // the first four digits of "2021-05-03"; anything else is cut to four bytes below
                const bool digits = value.size() >= 4 && std::all_of(value.begin(), value.begin() + 4, [](char c) { return c >= '0' && c <= '9'; });
                year = {true, digits ? value.substr(0, 4) : value, name};
                break;
            }
            case Field::Track: {
                track = 0;
                if (!e.value || value.empty()) break;   // a removal: no track
                const std::string_view all = track_digits(value);
                const auto n = parse_number(trim_zeros(all));
                if (n && *n >= 1 && *n <= 255 && (value.size() == all.size() || value[all.size()] == '/')) track = *n;
                else warn.push_back(std::string("ID3v1 ") + name + ": \"" + value + "\" is no track number from 1 to 255: the track is empty");
                break;
            }
            case Field::Genre: {
                genre = 255;
                if (!e.value || value.empty()) break;
                if (const auto g = genre_index(value)) genre = *g;
                else warn.push_back(std::string("ID3v1 ") + name + ": \"" + value + "\" is no ID3v1 genre: it is written as 255");
                break;
            }
            default: break;
        }
    }

    auto put = [&](size_t at, const Bytes& v) { std::copy(v.begin(), v.end(), built.bytes.begin() + static_cast<std::ptrdiff_t>(at)); };

    // an enhanced field continues a full v1 field: report the old continuation that the new value would pick up
    auto text_slot = [&](const TextEdit& t, size_t at, size_t plus_at, const char* key) {
        if (!t.set) return;
        const Bytes b = encode_field(t.utf8, 30, t.name, fallback, warn);
        put(at, b);
        const bool full = std::none_of(b.begin(), b.end(), [](std::byte x) { return x == std::byte{0}; });
        if (full && !plus.empty() && has_continuation(plus.subspan(plus_at, 60))) {
            built.stale_continuation.push_back(key);
            warn.push_back(std::string("ID3v1 ") + t.name + ": the value fills the 30 bytes and the enhanced tag still holds a continuation of the old text: it must be cleared");
        }
    };
    text_slot(title, kTitleAt, 4, "TITLE");
    text_slot(artist, kArtistAt, 64, "ARTIST");
    text_slot(album, kAlbumAt, 124, "ALBUM");
    if (year.set) put(kYearAt, encode_field(year.utf8, 4, year.name, fallback, warn));

    // comment and track: the layout is v1.1 when the track is set (after the edits); an edit of the comment alone keeps the layout of the old tag
    const bool v11 = track ? *track != 0 : old_v11;
    if (comment.set) {
        put(kCommentAt, encode_field(comment.utf8, v11 ? 28 : 30, comment.name, fallback, warn));
    } else if (v11 && !old_v11) {   // the track takes bytes 125 and 126 of the 30 byte comment
        for (const size_t i : {kV11Zero, kTrackAt}) {
            const std::byte b = built.bytes[i];
            if (b != std::byte{0} && b != std::byte{' '}) {
                warn.push_back("ID3v1 Comment: the comment was cut to 28 bytes for the track number");
                break;
            }
        }
    }
    if (track) {
        if (v11) {
            built.bytes[kV11Zero] = std::byte{0};
            built.bytes[kTrackAt] = static_cast<std::byte>(*track);
        } else if (old_v11 && !comment.set) {   // the track is removed (an edited comment has written the two bytes): back to the 30 byte comment
            built.bytes[kV11Zero] = std::byte{0};
            built.bytes[kTrackAt] = std::byte{0};
        }
    }
    if (genre) built.bytes[kGenreAt] = static_cast<std::byte>(*genre);
    return built;
}

void id3v1_check_exact(Field field, const std::string& value, TextFallback fallback) {
    const char* name = field_name(field);
    if (value.empty()) return;
    if (value.back() == ' ') throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "ID3v1 " + std::string(name) + ": \"" + value + "\" ends with a blank, which ID3v1 does not keep: a field is read without its trailing blanks");
    if (field == Field::Track) {
        const std::string_view digits = track_digits(value);
        const auto n = digits.size() == value.size() ? parse_number(trim_zeros(digits)) : std::nullopt;
        if (!n || *n < 1 || *n > 255) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "ID3v1 " + std::string(name) + ": \"" + value + "\" is no plain track number from 1 to 255");
        return;
    }
    if (field == Field::Genre) {
        if (!genre_index(value)) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "ID3v1 " + std::string(name) + ": \"" + value + "\" is no ID3v1 genre");
        return;
    }
    const size_t slot = field == Field::Year || field == Field::Date ? 4 : 30;
    std::vector<std::string> warnings;
    const Bytes all = encode_field(value, value.size() * 4 + 4, name, fallback, warnings);   // room for all of it: a warning now is a character the encoding lacks
    if (!warnings.empty()) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, warnings.front());
    const size_t used = static_cast<size_t>(std::find(all.begin(), all.end(), std::byte{0}) - all.begin());
    if (used > slot) throw Failure(AG4_VALUE_TOO_LARGE, "ID3v1 " + std::string(name) + ": " + std::to_string(used) + " bytes do not fit the " + std::to_string(slot) + " of the field");
}

}  // namespace ag4
