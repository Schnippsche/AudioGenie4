// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/asf_attributes.hpp"

#include "abi/guard.hpp"
#include "formats/asf_object.hpp"
#include "text/encoding.hpp"

#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

namespace ag4 {
namespace {

constexpr uint16_t kString = 0, kBytes = 1, kBool = 2, kDword = 3, kQword = 4, kWord = 5, kGuid = 6;

uint64_t le(std::span<const std::byte> b, uint64_t at, size_t n) noexcept {
    uint64_t v = 0;
    for (size_t i = n; i-- > 0;) v = (v << 8) | static_cast<unsigned>(b[static_cast<size_t>(at) + i]);
    return v;
}

const char* object_path(AsfAttributeObject which) {
    switch (which) {
        case AsfAttributeObject::Content: return "ContentDescription";
        case AsfAttributeObject::Extended: return "ExtendedContentDescription";
        case AsfAttributeObject::Metadata: return "Metadata";
        case AsfAttributeObject::Library: return "MetadataLibrary";
    }
    return "";
}

TagType tag_type(AsfAttributeObject which) {
    switch (which) {
        case AsfAttributeObject::Content: return TagType::AsfContent;
        case AsfAttributeObject::Extended: return TagType::AsfExtended;
        case AsfAttributeObject::Metadata: return TagType::AsfMetadata;
        case AsfAttributeObject::Library: return TagType::AsfMetadataLibrary;
    }
    return TagType::None;
}

// UTF-16LE to UTF-8 with the NULs at the end dropped; an odd length or a lone surrogate is reported through `problem`.
std::string wide(std::span<const std::byte> bytes, Budget& budget, const std::string& what, std::string& problem) {
    DecodedText d = decode_text_charged(bytes, Encoding::Utf16Bom, TextFallback::Latin1, budget);
    if (d.replaced) problem = what + " is not valid UTF-16: invalid units are replaced by U+FFFD";
    while (!d.utf8.empty() && d.utf8.back() == '\0') d.utf8.pop_back();
    return std::move(d.utf8);
}

std::string guid_text(std::span<const std::byte> b) {
    AsfGuid g{};
    std::copy_n(b.begin(), 16, g.begin());
    return asf_guid_text(g);
}

class Reader {
public:
    Reader(AsfAttributeObject which, std::span<const std::byte> payload, uint64_t object_offset, const std::vector<std::string>& languages,
           const Limits& limits, Budget& budget, Diagnostics& diagnostics)
        : which_(which), p_(payload), base_(object_offset + kAsfObjectHeader), languages_(languages), limits_(limits), budget_(budget), d_(diagnostics) {
        r_.tag.type = tag_type(which);
        r_.tag.position = TagPosition::Inside;
        r_.tag.range = {object_offset, kAsfObjectHeader + payload.size()};
    }

    AsfAttributesRead run();

private:
    void warn(uint64_t at, const std::string& key, std::string text) {
        d_.add(Severity::Warning, base_ + at, key.empty() ? std::string(object_path(which_)) : std::string(object_path(which_)) + "/" + key, std::move(text));
    }
    void damaged(uint64_t at, std::string text) {
        r_.tag.damaged = true;
        warn(at, "", std::move(text));
    }
    void content();
    void extended();
    void records();   // Metadata and Metadata Library
    // The item of one attribute; `at` is the position of its record in the payload, `value` the value bytes, `value_at` their position.
    void attribute(uint64_t at, uint64_t size, std::string name, uint16_t type, std::span<const std::byte> value, uint64_t value_at, uint16_t stream,
                   const std::string& language);
    void picture(Item& item, std::span<const std::byte> value, uint64_t value_at, uint64_t at, const std::string& key);

    AsfAttributeObject which_;
    std::span<const std::byte> p_;
    uint64_t base_;
    const std::vector<std::string>& languages_;
    const Limits& limits_;
    Budget& budget_;   // every string of the items is charged to budget.memory before it is allocated (tag_memory counts none of them again)
    Diagnostics& d_;
    AsfAttributesRead r_;
};

void Reader::content() {
    if (p_.size() < 10) {
        damaged(0, "the Content Description Object is too short for its five lengths");
        return;
    }
    static constexpr const char* kNames[5] = {"Title", "Author", "Copyright", "Description", "Rating"};
    uint64_t lens[5];
    for (size_t i = 0; i < 5; ++i) lens[i] = le(p_, i * 2, 2);
    uint64_t pos = 10;
    for (size_t i = 0; i < 5; ++i) {
        if (lens[i] > p_.size() - pos) {
            damaged(pos, std::string("the ") + kNames[i] + " runs past the end of the Content Description Object");
            return;
        }
        if (lens[i] != 0) {
            Item it;
            budget_.memory.add(std::strlen(kNames[i]));   // the key
            it.key = kNames[i];
            it.kind = ItemKind::Text;
            it.encoding = Encoding::Utf16Bom;
            it.raw = {base_ + pos, lens[i]};
            std::string problem;
            it.texts.push_back(wide(p_.subspan(static_cast<size_t>(pos), static_cast<size_t>(lens[i])), budget_, std::string("the ") + kNames[i], problem));
            if (!problem.empty()) warn(pos, it.key, problem);
            r_.tag.items.push_back(std::move(it));
        }
        pos += lens[i];
    }
    if (pos < p_.size()) d_.add(Severity::Info, base_ + pos, object_path(which_), std::to_string(p_.size() - pos) + " bytes behind the five strings of the Content Description Object");
}

void Reader::extended() {
    if (p_.size() < 2) {
        damaged(0, "the Extended Content Description Object is too short for its count");
        return;
    }
    const uint64_t count = le(p_, 0, 2);
    uint64_t pos = 2;
    for (uint64_t n = 0; n < count; ++n) {
        const uint64_t start = pos;
        if (p_.size() - pos < 2) {
            damaged(pos, "the Extended Content Description Object holds fewer descriptors than its count says");
            return;
        }
        const uint64_t nlen = le(p_, pos, 2);
        if (nlen > p_.size() - pos - 2 || p_.size() - pos - 2 - nlen < 4) {
            damaged(pos, "a descriptor runs past the end of the Extended Content Description Object");
            return;
        }
        const auto name_bytes = p_.subspan(static_cast<size_t>(pos + 2), static_cast<size_t>(nlen));
        pos += 2 + nlen;
        const uint16_t type = static_cast<uint16_t>(le(p_, pos, 2));
        const uint64_t vlen = le(p_, pos + 2, 2);
        pos += 4;
        if (vlen > p_.size() - pos) {
            damaged(start, "the value of a descriptor runs past the end of the Extended Content Description Object");
            return;
        }
        std::string problem;
        std::string name = wide(name_bytes, budget_, "a descriptor name", problem);
        if (!problem.empty()) warn(start, name, problem);
        attribute(start, pos + vlen - start, std::move(name), type, p_.subspan(static_cast<size_t>(pos), static_cast<size_t>(vlen)), pos, 0, {});
        pos += vlen;
    }
    if (pos < p_.size())
        d_.add(Severity::Info, base_ + pos, object_path(which_), std::to_string(p_.size() - pos) + " bytes behind the descriptors of the Extended Content Description Object");
}

void Reader::records() {
    if (p_.size() < 2) {
        damaged(0, std::string("the ") + object_path(which_) + " Object is too short for its count");
        return;
    }
    const bool library = which_ == AsfAttributeObject::Library;
    const uint64_t count = le(p_, 0, 2);
    uint64_t pos = 2;
    for (uint64_t n = 0; n < count; ++n) {
        const uint64_t start = pos;
        if (p_.size() - pos < 12) {
            damaged(pos, std::string("the ") + object_path(which_) + " Object holds fewer records than its count says");
            return;
        }
        const uint64_t first = le(p_, pos, 2);   // reserved (Metadata) or the language list index (Library)
        const uint16_t stream = static_cast<uint16_t>(le(p_, pos + 2, 2));
        const uint64_t nlen = le(p_, pos + 4, 2);
        const uint16_t type = static_cast<uint16_t>(le(p_, pos + 6, 2));
        const uint64_t dlen = le(p_, pos + 8, 4);
        pos += 12;
        if (nlen > p_.size() - pos || dlen > p_.size() - pos - nlen) {
            damaged(start, std::string("a record runs past the end of the ") + object_path(which_) + " Object");
            return;
        }
        std::string problem;
        std::string name = wide(p_.subspan(static_cast<size_t>(pos), static_cast<size_t>(nlen)), budget_, "an attribute name", problem);
        if (!problem.empty()) warn(start, name, problem);
        const uint64_t value_at = pos + nlen;
        std::string language;
        if (library) {
            if (first < languages_.size()) language = languages_[static_cast<size_t>(first)];
            else if (first != 0) warn(start, name, "the language index " + std::to_string(first) + " is outside the Language List");
        } else if (first != 0) {
            warn(start, name, "the reserved field of the record is " + std::to_string(first) + " (0 expected)");
        }
        if (stream > 127) warn(start, name, "the stream number " + std::to_string(stream) + " is above 127");
        attribute(start, value_at + dlen - start, std::move(name), type, p_.subspan(static_cast<size_t>(value_at), static_cast<size_t>(dlen)), value_at,
                  stream, language);
        pos = value_at + dlen;
    }
    if (pos < p_.size())
        d_.add(Severity::Info, base_ + pos, object_path(which_), std::to_string(p_.size() - pos) + " bytes behind the records of the " + object_path(which_) + " Object");
}

void Reader::picture(Item& item, std::span<const std::byte> v, uint64_t value_at, uint64_t at, const std::string& key) {
    // type u8, data size u32, MIME type (UTF-16LE, NUL-terminated), description (UTF-16LE, NUL-terminated), data
    const auto bad = [&](const char* why) {
        warn(at, key, std::string("WM/Picture: ") + why + ": the attribute stays binary data, no picture");
    };
    if (v.size() < 1 + 4 + 2 + 2) return bad("too short for a picture");
    const auto terminated = [&](size_t from) -> size_t {   // the position behind the NUL unit that ends the string, or 0
        for (size_t q = from; q + 2 <= v.size(); q += 2)
            if (v[q] == std::byte{0} && v[q + 1] == std::byte{0}) return q + 2;
        return 0;
    };
    const size_t mime_end = terminated(5);
    if (mime_end == 0) return bad("the MIME type is not terminated");
    const size_t desc_end = terminated(mime_end);
    if (desc_end == 0) return bad("the description is not terminated");
    const uint64_t size = le(v, 1, 4);
    const uint64_t rest = v.size() - desc_end;
    if (size > rest) return bad("the picture data are shorter than the size says");
    std::string problem;
    item.mime = wide(v.subspan(5, mime_end - 5), budget_, "the MIME type", problem);
    if (!problem.empty()) warn(at, key, problem);
    problem.clear();
    item.description = wide(v.subspan(mime_end, desc_end - mime_end), budget_, "the picture description", problem);
    if (!problem.empty()) warn(at, key, problem);
    if (size < rest)
        d_.add(Severity::Info, base_ + value_at + desc_end + size, std::string(object_path(which_)) + "/" + key,
               std::to_string(rest - size) + " bytes behind the picture data");
    const unsigned type = static_cast<unsigned>(v[0]);
    PictureInfo pic;
    if (type <= static_cast<unsigned>(PictureType::PublisherLogo)) {
        pic.type = static_cast<PictureType>(type);
    } else {
        pic.type = PictureType::Other;
        warn(at, key, "the picture type " + std::to_string(type) + " is above 20: read as Other");
    }
    budget_.memory.add(item.mime.size() + item.description.size());   // the copies of the PictureInfo
    pic.mime = item.mime;
    pic.description = item.description;
    pic.data = {base_ + value_at + desc_end, size};
    pic.size = size;
    item.kind = ItemKind::Picture;
    item.numbers = {type};
    item.payload = pic.data;
    item.value_size = size;
    item.encoding = Encoding::Utf16Bom;
    pic.item_index = r_.tag.items.size();
    r_.pictures.push_back(std::move(pic));
}

void Reader::attribute(uint64_t at, uint64_t size, std::string name, uint16_t type, std::span<const std::byte> v, uint64_t value_at, uint16_t stream,
                       const std::string& language) {
    if (r_.tag.items.size() >= limits_.max_items_per_tag)
        throw Failure(AG4_LIMIT_EXCEEDED, "more than " + std::to_string(limits_.max_items_per_tag) + " attributes in the " + object_path(which_) + " Object",
                      static_cast<int64_t>(base_ + at));
    Item item;
    item.key = std::move(name);
    item.raw = {base_ + at, size};
    item.stream = stream;
    budget_.memory.add(language.size());   // the copy of the language id
    item.language = language;
    const auto opaque = [&](const std::string& why) {
        item.kind = ItemKind::Opaque;
        warn(at, item.key, why);
    };
    switch (type) {
        case kString: {
            item.kind = ItemKind::Text;
            item.encoding = Encoding::Utf16Bom;
            std::string problem;
            item.texts.push_back(wide(v, budget_, "the value", problem));
            if (!problem.empty()) warn(at, item.key, problem);
            break;
        }
        case kBytes:
            item.kind = ItemKind::Binary;
            item.payload = ByteRange{base_ + value_at, v.size()};
            item.value_size = v.size();
            if (item.key == "WM/Picture") picture(item, v, value_at, at, item.key);
            break;
        case kBool: {
            const size_t expected = which_ == AsfAttributeObject::Extended ? 4 : 2;
            if (v.size() != 2 && v.size() != 4) {
                opaque("a BOOL of " + std::to_string(v.size()) + " bytes (2 or 4 expected)");
                break;
            }
            if (v.size() != expected)
                warn(at, item.key, "a BOOL of " + std::to_string(v.size()) + " bytes in " + object_path(which_) + " (" + std::to_string(expected) + " expected)");
            item.kind = ItemKind::Number;
            item.numbers = {le(v, 0, v.size())};
            break;
        }
        case kWord:
        case kDword:
        case kQword: {
            const size_t want = type == kWord ? 2 : (type == kDword ? 4 : 8);
            if (v.size() != want) {
                opaque(std::string(type == kWord ? "a WORD" : (type == kDword ? "a DWORD" : "a QWORD")) + " of " + std::to_string(v.size()) + " bytes (" +
                       std::to_string(want) + " expected)");
                break;
            }
            item.kind = ItemKind::Number;
            item.numbers = {le(v, 0, want)};
            break;
        }
        case kGuid:
            if (v.size() != 16) {
                opaque("a GUID of " + std::to_string(v.size()) + " bytes");
                break;
            }
            item.kind = ItemKind::Text;
            budget_.memory.add(36);   // the GUID in text form
            item.texts.push_back(guid_text(v));
            if (which_ != AsfAttributeObject::Library) warn(at, item.key, "the GUID type exists in the Metadata Library Object only (specification 4.8)");
            break;
        default: opaque("the value type " + std::to_string(type) + " is not defined"); break;
    }
    if (item.key.empty() && item.kind != ItemKind::Opaque) {
        warn(at, "", "an attribute without a name");
        item.kind = ItemKind::Opaque;
        item.texts.clear();
        item.numbers.clear();
        // a picture that was found without a name cannot happen: the name WM/Picture is not empty
    }
    r_.tag.items.push_back(std::move(item));
}

AsfAttributesRead Reader::run() {
    switch (which_) {
        case AsfAttributeObject::Content: content(); break;
        case AsfAttributeObject::Extended: extended(); break;
        case AsfAttributeObject::Metadata:
        case AsfAttributeObject::Library: records(); break;
    }
    return std::move(r_);
}

}  // namespace

AsfAttributesRead read_asf_attributes(AsfAttributeObject which, std::span<const std::byte> payload, uint64_t object_offset,
                                      const std::vector<std::string>& languages, const Limits& limits, Budget& budget, Diagnostics& diagnostics) {
    return Reader(which, payload, object_offset, languages, limits, budget, diagnostics).run();
}

}  // namespace ag4
