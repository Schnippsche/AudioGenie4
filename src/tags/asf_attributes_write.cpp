// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/asf_attributes_write.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "formats/asf_object.hpp"
#include "tags/fields.hpp"
#include "tags/fields_write.hpp"
#include "text/encoding.hpp"
#include "text/nocase.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <span>
#include <string_view>
#include <utility>
#include <variant>

namespace ag4 {
namespace {

using Bytes = std::vector<std::byte>;

enum Type : uint16_t { kString = 0, kBytes = 1, kBool = 2, kDword = 3, kQword = 4, kWord = 5, kGuid = 6 };   // specification 3.11 and 4.8
constexpr std::string_view kPicture = "WM/Picture";
constexpr std::array<const char*, 5> kContentNames = {"Title", "Author", "Copyright", "Description", "Rating"};
constexpr uint64_t kMax16 = 0xFFFF;

void put_le(Bytes& b, uint64_t v, int n) {
    std::array<std::byte, 8> bytes{};   // in one piece: GCC 15 warns of the growth byte by byte behind a reserve (free-nonheap-object)
    for (int i = 0; i < n; ++i) bytes[static_cast<size_t>(i)] = static_cast<std::byte>(v >> (8 * i) & 0xFF);
    b.insert(b.end(), bytes.begin(), bytes.begin() + n);
}
void put(Bytes& b, const Bytes& more) { b.insert(b.end(), more.begin(), more.end()); }
uint64_t le(const Bytes& b, size_t at, size_t n) {
    uint64_t v = 0;
    for (size_t i = n; i-- > 0;) v = (v << 8) | std::to_integer<uint64_t>(b[at + i]);
    return v;
}
Bytes slice(const Bytes& b, uint64_t from, uint64_t to) { return {b.begin() + static_cast<std::ptrdiff_t>(from), b.begin() + static_cast<std::ptrdiff_t>(to)}; }

[[noreturn]] void not_representable(const std::string& key, const std::string& why) { throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the attribute " + key + ": " + why); }

// UTF-16LE with the NUL at the end that the specification recommends.
Bytes wide(const std::string& key, const std::string& text) {
    Bytes b;
    b.reserve(text.size() * 2 + 2);
    const std::vector<char32_t> points = utf8_code_points(text, key.c_str());
    if (!points.empty() && (points.front() == 0xFEFF || points.front() == 0xFFFE)) not_representable(key, "a text that begins with a byte order mark reads back without it");
    for (const char32_t cp : points) {
        if (cp >= 0x10000) {
            put_le(b, 0xD800 + ((cp - 0x10000) >> 10), 2);
            put_le(b, 0xDC00 + ((cp - 0x10000) & 0x3FF), 2);
        } else {
            put_le(b, cp, 2);
        }
    }
    put_le(b, 0, 2);
    return b;
}

std::string text_of(const Bytes& raw) {
    std::string s = decode_text(raw, Encoding::Utf16Bom, TextFallback::Latin1).utf8;
    while (!s.empty() && s.back() == '\0') s.pop_back();
    return s;
}

bool all_digits(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

// ---- types

// The attribute list of the Windows Media Format SDK (asf-sources.md 10): the names whose value is no text.
uint16_t type_of_name(std::string_view name) {
    static constexpr std::array<std::pair<std::string_view, Type>, 38> kTypes = {{
        {"IsVBR", kBool}, {"WM/IsCompilation", kBool}, {"WM/MediaIsDelay", kBool}, {"WM/MediaIsFinale", kBool}, {"WM/MediaIsLive", kBool}, {"WM/MediaIsPremiere", kBool}, {"WM/MediaIsRepeat", kBool},
        {"WM/MediaIsSAP", kBool}, {"WM/MediaIsStereo", kBool}, {"WM/MediaIsSubtitled", kBool}, {"WM/MediaIsTape", kBool}, {"WM/VideoClosedCaptioning", kBool},
        {"AverageLevel", kDword}, {"PeakValue", kDword}, {"WM/PeakBitrate", kDword}, {"WM/SharedUserRating", kDword}, {"WM/VideoFrameRate", kDword}, {"WM/VideoHeight", kDword},
        {"WM/VideoWidth", kDword}, {"WM/WMADRCAverageReference", kDword}, {"WM/WMADRCAverageTarget", kDword}, {"WM/WMADRCPeakReference", kDword}, {"WM/WMADRCPeakTarget", kDword},
        {"WM/ASFPacketCount", kQword}, {"WM/ASFSecurityObjectsSize", kQword}, {"WM/EncodingTime", kQword},
        {"WM/MediaClassPrimaryID", kGuid}, {"WM/MediaClassSecondaryID", kGuid}, {"WM/WMCollectionGroupID", kGuid}, {"WM/WMCollectionID", kGuid}, {"WM/WMContentID", kGuid},
        {"WM/ContainerFormat", kBytes}, {"WM/Lyrics_Synchronised", kBytes}, {"WM/MCDI", kBytes}, {kPicture, kBytes}, {"WM/StreamTypeInfo", kBytes}, {"WM/Text", kBytes},
        {"WM/UserWebURL", kBytes},
    }};
    const auto at = std::find_if(kTypes.begin(), kTypes.end(), [&](const auto& t) { return t.first == name; });
    return at == kTypes.end() ? static_cast<uint16_t>(kString) : static_cast<uint16_t>(at->second);
}

bool is_number(uint16_t type) { return type == kBool || type == kDword || type == kQword || type == kWord; }

size_t width_of(AsfAttributeObject which, uint16_t type) {
    switch (type) {
        case kBool: return which == AsfAttributeObject::Extended ? 4 : 2;
        case kWord: return 2;
        case kDword: return 4;
        default: return 8;
    }
}

Bytes number(const std::string& key, const std::string& text, uint16_t type, size_t width) {
    const bool read = type == kBool ? width == 2 || width == 4 : width == width_of(AsfAttributeObject::Library, type);   // what no reader takes for a number stays
    if (!read) not_representable(key, "its number has " + std::to_string(width) + " bytes in the file: only ag4_set_item_bytes and ag4_remove_item can change it");
    const uint64_t most = type == kBool ? 1 : width == 8 ? UINT64_MAX : (uint64_t{1} << (8 * width)) - 1;
    bool good = all_digits(text);
    uint64_t v = 0;
    for (const char c : text) {
        const uint64_t digit = good ? static_cast<uint64_t>(c - '0') : 0;
        good = good && digit <= most && v <= (most - digit) / 10;
        if (!good) break;
        v = v * 10 + digit;
    }
    if (!good) not_representable(key, "it holds a whole number from 0 to " + std::to_string(most) + ", not \"" + text + "\"");
    Bytes b;
    put_le(b, v, static_cast<int>(width));
    return b;
}

Bytes guid(const std::string& key, const std::string& text) {
    const auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    std::array<std::byte, 16> plain{};
    size_t n = 0;   // hexadecimal digits so far
    bool good = text.size() == 36;
    for (size_t i = 0; good && i < text.size(); ++i) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        const int d = digit(text[i]);
        good = dash ? text[i] == '-' : d >= 0;
        if (dash || !good) continue;
        plain[n / 2] = static_cast<std::byte>((std::to_integer<int>(plain[n / 2]) << 4) | d);
        ++n;
    }
    if (!good) not_representable(key, "it holds a GUID (8-4-4-4-12 hexadecimal digits), not \"" + text + "\"");
    static constexpr std::array<size_t, 16> kOrder = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};   // the first three parts are little endian
    Bytes b;
    for (const size_t i : kOrder) b.push_back(plain[i]);
    return b;
}

// ---- the records

struct Record {
    std::vector<uint64_t> ids;
    std::string name;      // as the reader shows it
    Bytes name_raw;
    uint16_t type = kString;
    Bytes value;
    uint16_t stream = 0, index = 0;   // `index`: into the Language List (Metadata Library), else the reserved field
    Bytes raw;             // the record as it is stored; empty once it was changed
};

struct Dropped {
    uint64_t id = 0;
    std::string key;
};

struct State {
    AsfAttributeObject which = AsfAttributeObject::Content;
    std::vector<Record> records;
    Bytes tail;                       // behind the last record
    Bytes original;
    std::vector<Dropped> dropped;     // the IDs a field change of this set took
    std::vector<uint64_t> withdrawn;  // the IDs of the pictures added and removed again in this set
    AsfLanguages* languages = nullptr;
    AsfBuilt out;
};

struct Value {
    uint16_t type = kString;
    Bytes bytes;
};

bool has_id(const std::vector<uint64_t>& ids, uint64_t id) { return id != 0 && std::find(ids.begin(), ids.end(), id) != ids.end(); }

Record* find_live(State& s, uint64_t id) {
    const auto at = std::find_if(s.records.begin(), s.records.end(), [&](const Record& r) { return has_id(r.ids, id); });
    return at == s.records.end() ? nullptr : &*at;
}

const Dropped* find_dropped(const State& s, uint64_t id) {
    const auto at = std::find_if(s.dropped.begin(), s.dropped.end(), [&](const Dropped& d) { return id != 0 && d.id == id; });
    return at == s.dropped.end() ? nullptr : &*at;
}

Record& require_id(State& s, uint64_t id) {
    if (Record* r = find_live(s, id)) return *r;
    if (const Dropped* d = find_dropped(s, id)) throw Failure(AG4_UNSUPPORTED, "the attribute " + d->key + " was removed by a field change in this set of changes: a text call cannot change it");
    throw Failure(AG4_INTERNAL, "the change names an attribute that the object does not hold");
}

void take_id(State& s, Record& r, uint64_t id) {
    if (id == 0) return;
    std::erase_if(s.dropped, [&](const Dropped& d) { return d.id == id; });
    if (!has_id(r.ids, id)) r.ids.push_back(id);
}

// Every record goes for which `goes` says so; how many went.
template <class Goes>
size_t drop_if(State& s, const Goes& goes) {
    return std::erase_if(s.records, [&](const Record& r) {
        if (!goes(r)) return false;
        for (const uint64_t id : r.ids) s.dropped.push_back(Dropped{id, r.name});
        return true;
    });
}

void check_size(AsfAttributeObject which, const std::string& key, const Bytes& value) {
    if (which == AsfAttributeObject::Library || value.size() <= kMax16) return;
    throw Failure(AG4_VALUE_TOO_LARGE, "the attribute " + key + " has " + std::to_string(value.size()) + " bytes: the " + asf_object_name(which) +
                                           " Object holds at most 65,535 for a value, only the Metadata Library Object (AG4_TAG_ASF_METADATA_LIBRARY) holds more");
}

void set_value(State& s, Record& r, Value v) {
    if (v.type == r.type && v.bytes == r.value) return;   // as the request wants it already
    check_size(s.which, r.name, v.bytes);
    r.type = v.type;
    r.value = std::move(v.bytes);
    r.raw.clear();
}

Record& add_record(State& s, const std::string& name, Value v, uint16_t index = 0) {
    check_size(s.which, name, v.bytes);
    Record r;
    r.name = name;
    if (s.which != AsfAttributeObject::Content) r.name_raw = wide(name, name);
    if (r.name_raw.size() > kMax16) throw Failure(AG4_VALUE_TOO_LARGE, "the name of an attribute has at most 32,766 characters");
    r.type = v.type;
    r.value = std::move(v.bytes);
    r.index = index;
    s.records.push_back(std::move(r));
    return s.records.back();
}

// G9: a text for the attribute `key`.  `old`: the record it replaces, which keeps its type and its width.
Value encode_text(AsfAttributeObject which, const std::string& key, const std::string& text, const Record* old) {
    uint16_t type = old ? old->type : type_of_name(key);
    if (!old && type == kGuid && which != AsfAttributeObject::Library) type = kString;   // the type exists in the Metadata Library only (4.8)
    if (type == kString) return {type, wide(key, text)};
    if (type == kGuid) return {type, guid(key, text)};
    if (is_number(type)) return {type, number(key, text, type, old ? old->value.size() : width_of(which, type))};
    if (key == kPicture) not_representable(key, "it holds a picture, not text: use ag4_add_picture");
    not_representable(key, type == kBytes ? "it holds bytes, not text: use ag4_set_item_bytes, or remove it first" : "its value type " + std::to_string(type) + " is not defined: use ag4_set_item_bytes, or remove it first");
}

// ---- fields

struct AsfFieldNames {
    std::vector<std::string> names;   // all that the reader takes for the field
    bool first_only = false;          // the others are read, never written (G8)
};

AsfFieldNames names_of(Field field) {
    switch (field) {
        case Field::Title: return {{"Title"}};
        case Field::Artist: return {{"Author"}};
        case Field::Album: return {{"WM/AlbumTitle"}};
        case Field::AlbumArtist: return {{"WM/AlbumArtist"}};
        case Field::Composer: return {{"WM/Composer"}};
        case Field::Genre: return {{"WM/Genre", "WM/GenreID"}, true};
        case Field::Year:
        case Field::Date: return {{"WM/Year"}};
        case Field::Track:
        case Field::TrackTotal: return {{"WM/TrackNumber", "WM/Track"}, true};
        case Field::Disc:
        case Field::DiscTotal: return {{"WM/PartOfSet"}};
        case Field::Comment: return {{"Description"}};
        case Field::Lyrics: return {{"WM/Lyrics"}};
        case Field::Copyright: return {{"Copyright"}};
        case Field::Encoder: return {{"WM/EncodingSettings", "WM/ToolName"}};
        case Field::Bpm: return {{"WM/BeatsPerMinute"}};
        case Field::Isrc: return {{"WM/ISRC"}};
        case Field::Rating: return {{"WM/SharedUserRating"}};
        case Field::Compilation: return {{"WM/IsCompilation"}};
        case Field::ReplayGainTrack: return {{"REPLAYGAIN_TRACK_GAIN"}};
        case Field::ReplayGainAlbum: return {{"REPLAYGAIN_ALBUM_GAIN"}};
        default: return {};
    }
}

bool is_total(Field f) { return f == Field::TrackTotal || f == Field::DiscTotal; }
bool is_pair(Field f) { return f == Field::Track || f == Field::Disc || is_total(f); }

bool of_key(const Record& r, std::string_view key) { return r.stream == 0 && r.name == key; }
bool of_field_name(const Record& r, std::string_view name) { return r.stream == 0 && asf_is_name(r.name, name); }

Record* first_of(State& s, std::string_view key) {
    const auto at = std::find_if(s.records.begin(), s.records.end(), [&](const Record& r) { return of_field_name(r, key); });
    return at == s.records.end() ? nullptr : &*at;
}

// The text of a number and its total; none for a value that is neither a text nor a number.
std::string pair_text(const Record& r) {
    if (r.type == kString) return text_of(r.value);
    return is_number(r.type) && r.value.size() <= 8 ? std::to_string(le(r.value, 0, r.value.size())) : std::string();
}

// A field is all of its records: `value` null, they all go, else one of them holds the value (`encode` gets the record it replaces, or null) and the others go.
template <class Encode>
void write_field(State& s, Field field, bool removal, const Encode& encode) {
    const AsfFieldNames names = names_of(field);
    const auto of_field = [&](const Record& r) { return std::any_of(names.names.begin(), names.names.end(), [&](const std::string& n) { return of_field_name(r, n); }); };
    if (removal) {
        drop_if(s, of_field);
        return;
    }
    Record* at = nullptr;
    for (const std::string& n : names.names)
        if (at == nullptr && (!names.first_only || n == names.names.front())) at = first_of(s, n);
    if (at != nullptr) set_value(s, *at, encode(at));
    else at = &add_record(s, names.names.front(), encode(nullptr));
    const std::string key = at->name;
    bool other = false, further = false, seen = false;
    drop_if(s, [&](const Record& r) {
        if (!of_field(r)) return false;
        if (r.name == key && !std::exchange(seen, true)) return false;   // the first of its name is the one that was written
        (r.name == key ? further : other) = true;
        return true;
    });
    if (further) s.out.infos.push_back("the further values of " + key + " were removed: the field " + field_name(field) + " is all of them");
    if (other) s.out.infos.push_back("the attribute " + (key == names.names.front() ? names.names.back() : names.names.front()) + " was removed: it holds the field " + field_name(field) + " beside " + key);
}

// "n/total" in one attribute.  A number with a slash sets both halves, one without keeps the total; an edited total wins over the part behind the slash.
void apply_pair(State& s, const EditSet& edits, Field number_field, Field total_field) {
    const AsfFieldNames names = names_of(number_field);
    const FieldEdit *number_edit = edits.find(number_field), *total_edit = edits.find(total_field);
    std::string stored;
    if (const Record* r = first_of(s, names.names.front())) {
        stored = pair_text(*r);
    } else if (const Record* zero_based = names.names.size() > 1 ? first_of(s, names.names.back()) : nullptr) {   // WM/Track counts from 0 (G8)
        stored = pair_text(*zero_based);
        if (all_digits(stored) && stored.size() <= 9) stored = std::to_string(std::stoul(stored) + 1);
    }
    std::string number_part, total;
    const auto split = [&](const std::string& v) {
        const size_t slash = v.find('/');
        number_part = v.substr(0, slash);
        if (slash != std::string::npos) total = v.substr(slash + 1);
    };
    split(stored);
    if (number_edit) split(number_edit->value.value_or(std::string()));
    if (total_edit && !number_edit && total.empty() && total_edit->value.value_or(std::string()).empty()) return;   // no total to remove
    if (total_edit) total = total_edit->value.value_or(std::string());
    const std::string text = total.empty() ? number_part : number_part + "/" + total;
    write_field(s, number_edit ? number_field : total_field, text.empty(), [&](const Record* old) {
        if (old && stored == text) return Value{old->type, old->value};
        return encode_text(s.which, names.names.front(), text, old && !(is_number(old->type) && !all_digits(text)) ? old : nullptr);   // a number becomes a text for "n/total"
    });
}

void apply_batch(State& s, const EditSet& edits) {
    for (const FieldEdit& e : edits.edits()) asf_check_field(s.which, e.field, e.value ? &*e.value : nullptr);
    bool track = false, disc = false;
    for (const FieldEdit& e : edits.edits()) {
        if (!is_pair(e.field)) {
            write_field(s, e.field, !e.value, [&](const Record* old) { return encode_text(s.which, old ? old->name : names_of(e.field).names.front(), *e.value, old); });
        } else if (e.field == Field::Track || e.field == Field::TrackTotal) {
            if (!std::exchange(track, true)) apply_pair(s, edits, Field::Track, Field::TrackTotal);
        } else if (!std::exchange(disc, true)) {
            apply_pair(s, edits, Field::Disc, Field::DiscTotal);
        }
    }
}

// ---- items

const std::string* language_of(const State& s, const Record& r) {
    return s.which == AsfAttributeObject::Library && r.index < s.languages->names.size() ? &s.languages->names[r.index] : nullptr;
}

// The place of a language in the Language List; one that the list lacks goes to its end.
uint16_t index_of(State& s, const std::string& language) {
    std::vector<std::string>& names = s.languages->names;
    const auto at = std::find_if(names.begin(), names.end(), [&](const std::string& n) { return equal_nocase(n, language); });
    if (at == names.end()) {
        if (!s.languages->can_grow)
            throw Failure(AG4_UNSUPPORTED, "the language " + language + " is not in the Language List of the file, and none can be added: the file has no such list, a damaged one, or something that names a place behind its end");
        if (names.size() >= kMax16) throw Failure(AG4_LIMIT_EXCEEDED, "the Language List holds 65,535 languages: no further one fits");
        if (wide("language", language).size() > 255) throw Failure(AG4_VALUE_TOO_LARGE, "a language has at most 126 characters");
        names.push_back(language);
        return static_cast<uint16_t>(names.size() - 1);
    }
    return static_cast<uint16_t>(at - names.begin());
}

void require_key(const State& s, const ItemChange& c) {
    if (s.which == AsfAttributeObject::Content) {
        if (std::find(kContentNames.begin(), kContentNames.end(), c.key) == kContentNames.end())
            throw Failure(AG4_INVALID_ARGUMENT, "\"" + c.key + "\" is no text of the Content Description Object: Title, Author, Copyright, Description or Rating");
        if (c.op == ItemOp::SetBytes) throw Failure(AG4_UNSUPPORTED, "the Content Description Object holds texts: use ag4_set_item_text");
    }
    if (c.key.empty()) throw Failure(AG4_INVALID_ARGUMENT, "an attribute has a name");
    if (!c.language.empty() && s.which != AsfAttributeObject::Library)
        throw Failure(AG4_INVALID_ARGUMENT, std::string("an attribute of the ") + asf_object_name(s.which) + " Object has no language");
}

void set_by_key(State& s, const ItemChange& c) {
    const auto encode = [&](const Record* old) { return c.op == ItemOp::SetBytes ? Value{kBytes, bytes_of(c)} : encode_text(s.which, c.key, c.text, old); };
    if (Record* r = find_live(s, c.target)) {   // a call made or found it before
        set_value(s, *r, encode(r));
        return;
    }
    require_key(s, c);
    const uint16_t index = c.language.empty() ? uint16_t{0} : index_of(s, c.language);
    const auto same = [&](const Record& r) {
        const std::string* language = language_of(s, r);
        return of_key(r, c.key) && (c.language.empty() || (language != nullptr && equal_nocase(*language, c.language)));
    };
    const auto found = std::find_if(s.records.begin(), s.records.end(), same);
    if (found == s.records.end()) {
        take_id(s, add_record(s, c.key, encode(nullptr), index), c.target);
        return;
    }
    const auto values = std::count_if(s.records.begin(), s.records.end(), same);
    if (values > 1)
        s.out.warnings.push_back(std::string("the ") + asf_object_name(s.which) + " Object holds " + std::to_string(values - 1) + " further values of " + c.key + ": only the first was changed");
    set_value(s, *found, encode(&*found));
    take_id(s, *found, c.target);
}

void append_text(State& s, const ItemChange& c) {
    const Record& r = require_id(s, c.target);
    if (s.which == AsfAttributeObject::Content) throw Failure(AG4_UNSUPPORTED, "the Content Description Object holds one value of " + r.name + ": text cannot be appended");
    if (r.type != kString) throw Failure(AG4_UNSUPPORTED, "the attribute " + r.name + " holds no text: only a text attribute takes a further value");
    Record more;
    more.name = r.name;
    more.name_raw = r.name_raw;
    more.stream = r.stream;
    more.index = r.index;
    more.value = wide(r.name, c.text);
    check_size(s.which, r.name, more.value);
    if (s.which != AsfAttributeObject::Library)   // G11
        s.out.infos.push_back("many programs read only the first value of an attribute outside the Metadata Library Object: " + r.name + " has several now");
    size_t last = 0;
    for (size_t i = 0; i < s.records.size(); ++i)
        if (s.records[i].name == more.name && s.records[i].stream == more.stream && s.records[i].index == more.index) last = i;
    s.records.insert(s.records.begin() + static_cast<std::ptrdiff_t>(last) + 1, std::move(more));
}

// WM_PICTURE as it is stored (asf-sources.md 6): type, size, media type, description, data.
void add_picture(State& s, const ItemChange& c) {
    if (s.which == AsfAttributeObject::Content || c.key != kPicture) throw Failure(AG4_INTERNAL, "a picture for an object that holds none");
    const Bytes& image = bytes_of(c);
    if (image.size() > UINT32_MAX) throw Failure(AG4_VALUE_TOO_LARGE, "a picture of an ASF file has at most 4,294,967,295 bytes");
    const Bytes mime = wide(c.key, c.picture.mime), description = wide(c.key, c.description);
    Bytes v;
    v.reserve(5 + mime.size() + description.size() + image.size());
    put_le(v, static_cast<uint64_t>(c.picture.type), 1);
    put_le(v, image.size(), 4);
    put(v, mime);
    put(v, description);
    put(v, image);
    take_id(s, add_record(s, c.key, Value{kBytes, std::move(v)}), c.target);
    s.out.infos.insert(s.out.infos.end(), c.notes.begin(), c.notes.end());
}

// A mapped or named field: one attribute of the name stays, with the text, or none; those of one stream and the binary ones are no value of a field.
void apply_entry(State& s, const ItemChange& c) {
    bool keep = c.op == ItemOp::SetEntry;
    std::erase_if(s.records, [&](const Record& r) {
        if (r.stream != 0 || r.type == kBytes || !equal_nocase(r.name, c.key) || std::exchange(keep, false)) return false;
        for (const uint64_t id : r.ids) s.dropped.push_back(Dropped{id, r.name});
        return true;
    });
    if (c.op == ItemOp::RemoveEntry) return;
    const auto kept = std::find_if(s.records.begin(), s.records.end(), [&](const Record& r) { return r.stream == 0 && r.type != kBytes && equal_nocase(r.name, c.key); });
    if (kept != s.records.end()) {
        set_value(s, *kept, encode_text(s.which, kept->name, c.text, &*kept));
        return;
    }
    require_key(s, c);
    (void)add_record(s, c.key, encode_text(s.which, c.key, c.text, nullptr), 0);
}

void apply_item(State& s, const ItemChange& c) {
    if (c.op != ItemOp::AddPicture && std::find(s.withdrawn.begin(), s.withdrawn.end(), c.target) != s.withdrawn.end()) return;
    switch (c.op) {
        case ItemOp::SetText:
        case ItemOp::SetBytes: set_by_key(s, c); return;
        case ItemOp::AppendText: append_text(s, c); return;
        case ItemOp::ReplaceText: {
            Record& r = require_id(s, c.target);
            set_value(s, r, encode_text(s.which, r.name, c.text, &r));
            return;
        }
        case ItemOp::SetEntry:
        case ItemOp::RemoveEntry: apply_entry(s, c); return;
        case ItemOp::Remove:
            if (std::erase_if(s.records, [&](const Record& r) { return has_id(r.ids, c.target); }) == 0 && !find_dropped(s, c.target))
                throw Failure(AG4_INTERNAL, "the change names an attribute that the object does not hold");
            return;
        case ItemOp::AddPicture:
            if (c.withdrawn) s.withdrawn.push_back(c.target);
            else add_picture(s, c);
            return;
    }
    throw Failure(AG4_INTERNAL, "an unknown item operation");
}

// ---- the object

void load(State& s, const TagInstance& tag, const ByteSource& src, const Limits& limits) {
    const std::string name = std::string("the ") + asf_object_name(s.which) + " Object";
    if (tag.damaged) throw Failure(AG4_UNSUPPORTED, name + " is damaged: it can be removed, not changed", static_cast<int64_t>(tag.range.offset));
    require_within(tag.range.length, limits.max_tag_size, name);
    const auto wrong = [&] { return Failure(AG4_INTERNAL, "the items of the model are not those of " + name, static_cast<int64_t>(tag.range.offset)); };
    s.original.resize(static_cast<size_t>(tag.range.length));
    read_exact(src, tag.range.offset, s.original);
    const Bytes& d = s.original;
    const size_t fixed = kAsfObjectHeader + (s.which == AsfAttributeObject::Content ? 10 : 2);
    if (d.size() < fixed) throw wrong();
    size_t at = fixed;
    const auto need = [&](uint64_t n) { if (n > d.size() - at) throw wrong(); };
    size_t next = 0;   // of the items of the model, which stand in the order of the records
    const auto keep = [&](Record r, size_t from) {
        if (next == tag.items.size() || tag.items[next].raw.offset != tag.range.offset + from || tag.items[next].raw.length != at - from) throw wrong();
        r.name = tag.items[next].key;
        if (tag.items[next].id != 0) r.ids.push_back(tag.items[next].id);
        ++next;
        s.records.push_back(std::move(r));
    };
    if (s.which == AsfAttributeObject::Content) {
        for (size_t i = 0; i < kContentNames.size(); ++i) {
            const size_t n = static_cast<size_t>(le(d, kAsfObjectHeader + 2 * i, 2));
            need(n);
            const size_t from = at;
            at += n;
            Record r;
            r.value = slice(d, from, at);
            if (n != 0) keep(std::move(r), from);
        }
    } else {
        const uint64_t count = le(d, kAsfObjectHeader, 2);
        const bool extended = s.which == AsfAttributeObject::Extended;
        for (uint64_t i = 0; i < count; ++i) {
            const size_t from = at;
            Record r;
            size_t value = 0, name_size = 0;
            const auto take = [&](size_t n) {
                need(n);
                at += n;
                return static_cast<size_t>(le(d, at - n, n));
            };
            if (!extended) {
                r.index = static_cast<uint16_t>(take(2));
                r.stream = static_cast<uint16_t>(take(2));
            }
            name_size = take(2);
            if (!extended) {
                r.type = static_cast<uint16_t>(take(2));
                value = take(4);
            }
            need(name_size);
            r.name_raw = slice(d, at, at + name_size);
            at += name_size;
            if (extended) {
                r.type = static_cast<uint16_t>(take(2));
                value = take(2);
            }
            need(value);
            r.value = slice(d, at, at + value);
            at += value;
            r.raw = slice(d, from, at);
            keep(std::move(r), from);
        }
    }
    if (next != tag.items.size()) throw wrong();
    s.tail = slice(d, at, d.size());
}

void put_record(Bytes& b, AsfAttributeObject which, const Record& r) {
    if (!r.raw.empty()) {
        put(b, r.raw);
        return;
    }
    const bool extended = which == AsfAttributeObject::Extended;
    if (!extended) {
        put_le(b, r.index, 2);
        put_le(b, r.stream, 2);
    }
    put_le(b, r.name_raw.size(), 2);
    if (extended) {
        put(b, r.name_raw);
        put_le(b, r.type, 2);
        put_le(b, r.value.size(), 2);
    } else {
        put_le(b, r.type, 2);
        put_le(b, r.value.size(), 4);
        put(b, r.name_raw);
    }
    put(b, r.value);
}

Bytes object_of(const State& s, const Limits& limits) {
    Bytes payload;
    if (s.which == AsfAttributeObject::Content) {
        std::array<const Record*, kContentNames.size()> held{};
        for (const Record& r : s.records)
            for (size_t i = 0; i < kContentNames.size(); ++i)
                if (r.name == kContentNames[i]) held[i] = &r;
        for (const Record* r : held) put_le(payload, r ? r->value.size() : 0, 2);
        for (const Record* r : held)
            if (r) put(payload, r->value);
    } else {
        if (s.records.size() > kMax16) throw Failure(AG4_LIMIT_EXCEEDED, std::string("the ") + asf_object_name(s.which) + " Object holds at most 65,535 attributes");
        put_le(payload, s.records.size(), 2);
        for (const Record& r : s.records) {
            put_record(payload, s.which, r);
            require_within(payload.size(), limits.max_tag_size, std::string("the ") + asf_object_name(s.which) + " Object");
        }
    }
    put(payload, s.tail);
    const AsfGuid& id = s.which == AsfAttributeObject::Content    ? asf_id::kContentDescription
                        : s.which == AsfAttributeObject::Extended ? asf_id::kExtendedContentDescription
                        : s.which == AsfAttributeObject::Metadata ? asf_id::kMetadata
                                                                  : asf_id::kMetadataLibrary;
    Bytes b(id.begin(), id.end());
    put_le(b, kAsfObjectHeader + payload.size(), 8);
    put(b, payload);
    require_within(b.size(), limits.max_tag_size, std::string("the ") + asf_object_name(s.which) + " Object");
    return b;
}

State apply_changes(AsfAttributeObject which, const TagInstance* tag, const ByteSource& src, const std::vector<TagChange>& changes, AsfLanguages& languages, const Limits& limits) {
    State s;
    s.which = which;
    s.languages = &languages;
    const size_t stored_languages = languages.names.size();
    if (tag) load(s, *tag, src, limits);
    for (size_t i = 0; i < changes.size();) {
        if (std::holds_alternative<FieldEdit>(changes[i])) {
            EditSet batch;   // a run of field changes is one batch; Year and Date are one slot, the later call wins
            for (; i < changes.size() && std::holds_alternative<FieldEdit>(changes[i]); ++i) {
                const FieldEdit& e = std::get<FieldEdit>(changes[i]);
                const Field field = e.field == Field::Year ? Field::Date : e.field;
                if (e.value) batch.set(field, *e.value);
                else batch.remove(field);
            }
            apply_batch(s, batch);
        } else if (const ItemChange* c = std::get_if<ItemChange>(&changes[i])) {
            apply_item(s, *c);
            ++i;
        } else {
            throw Failure(AG4_INTERNAL, "general fields are not resolved into ASF attributes");
        }
    }
    const auto used = [&](size_t index) { return std::any_of(s.records.begin(), s.records.end(), [&](const Record& r) { return r.index == index; }); };
    while (languages.names.size() > stored_languages && !used(languages.names.size() - 1)) languages.names.pop_back();   // the attribute that brought it went again
    require_within(s.records.size(), limits.max_items_per_tag, "the number of attributes");
    return s;
}

// The object as built is read again: one that reads as damaged or with other attributes is a fault of this code and never written.
void check_built(const State& s, const Bytes& object, const Limits& limits) {
    Budget budget(limits);
    Diagnostics ignored;
    const AsfAttributesRead r = read_asf_attributes(s.which, std::span<const std::byte>(object).subspan(kAsfObjectHeader), 0, s.languages->names, limits, budget, ignored);
    bool same = !r.tag.damaged && r.tag.items.size() == s.records.size();
    for (const Item& i : r.tag.items) same = same && std::any_of(s.records.begin(), s.records.end(), [&](const Record& x) { return x.name == i.key; });
    if (!same) throw Failure(AG4_INTERNAL, std::string("the new ") + asf_object_name(s.which) + " Object does not read back as it was planned");
}

}  // namespace

std::optional<AsfAttributeObject> asf_attribute_object(TagType type) {
    switch (type) {
        case TagType::AsfContent: return AsfAttributeObject::Content;
        case TagType::AsfExtended: return AsfAttributeObject::Extended;
        case TagType::AsfMetadata: return AsfAttributeObject::Metadata;
        case TagType::AsfMetadataLibrary: return AsfAttributeObject::Library;
        default: return std::nullopt;
    }
}

TagType asf_tag_type(AsfAttributeObject which) {
    switch (which) {
        case AsfAttributeObject::Content: return TagType::AsfContent;
        case AsfAttributeObject::Extended: return TagType::AsfExtended;
        case AsfAttributeObject::Metadata: return TagType::AsfMetadata;
        case AsfAttributeObject::Library: break;
    }
    return TagType::AsfMetadataLibrary;
}

const char* asf_object_name(AsfAttributeObject which) {
    switch (which) {
        case AsfAttributeObject::Content: return "Content Description";
        case AsfAttributeObject::Extended: return "Extended Content Description";
        case AsfAttributeObject::Metadata: return "Metadata";
        case AsfAttributeObject::Library: break;
    }
    return "Metadata Library";
}

bool asf_is_picture_key(const std::string& key) { return key == kPicture; }

std::vector<std::byte> asf_text_bytes(const std::string& key, const std::string& text) { return wide(key, text); }

void asf_check_field(AsfAttributeObject which, Field field, const std::string* value) {
    if (field == Field::None) throw Failure(AG4_INVALID_ARGUMENT, "Field::None cannot be edited");
    const AsfFieldNames names = names_of(field);
    if (names.names.empty()) throw Failure(AG4_UNSUPPORTED, std::string("the field ") + field_name(field) + " has no attribute in ASF files");
    if (which == AsfAttributeObject::Content && std::find(kContentNames.begin(), kContentNames.end(), names.names.front()) == kContentNames.end())
        throw Failure(AG4_UNSUPPORTED, std::string("the Content Description Object has a place for title, artist, copyright and comment only: the field ") + field_name(field) +
                                           " goes into the Extended Content Description Object (AG4_TAG_ASF_EXTENDED)");
    if (value && field == Field::Compilation && *value != "0" && *value != "1") not_representable(names.names.front(), "it is 0 or 1, not \"" + *value + "\"");
    if (!value || !is_pair(field)) return;
    const auto slashes = std::count(value->begin(), value->end(), '/');
    if (is_total(field) && slashes > 0) throw Failure(AG4_INVALID_ARGUMENT, std::string("the value of ") + field_name(field) + " must not contain a slash");
    if (slashes > 1) throw Failure(AG4_INVALID_ARGUMENT, std::string("the value of ") + field_name(field) + " has more than one slash");
}

std::vector<Mp4LiveItem> asf_live_attributes(AsfAttributeObject which, const TagInstance* tag, const ByteSource& src, const std::vector<TagChange>& changes, AsfLanguages languages,
                                             const Limits& limits) {
    const State s = apply_changes(which, tag, src, changes, languages, limits);
    std::vector<Mp4LiveItem> out;
    for (const Record& r : s.records) {
        const std::string* language = language_of(s, r);
        out.push_back(Mp4LiveItem{r.ids, r.name, r.type == kString || r.type == kGuid ? ItemKind::Text : is_number(r.type) ? ItemKind::Number : ItemKind::Binary, language ? *language : std::string()});
    }
    return out;
}

AsfBuilt build_asf_attributes(AsfAttributeObject which, const TagInstance* tag, const ByteSource& src, const std::vector<TagChange>& changes, AsfLanguages& languages,
                              const Limits& limits) {
    State s = apply_changes(which, tag, src, changes, languages, limits);
    if (!s.records.empty()) {
        s.out.object = object_of(s, limits);
        if (s.out.object != s.original) check_built(s, s.out.object, limits);
    }
    s.out.unchanged = tag && s.out.object == s.original;
    if (s.out.unchanged) {
        s.out.infos.clear();
        s.out.warnings.clear();
    }
    return std::move(s.out);
}

}  // namespace ag4
