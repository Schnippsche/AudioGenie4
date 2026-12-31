// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/vorbis_comment.hpp"

#include "abi/guard.hpp"
#include "tags/flac_picture.hpp"
#include "text/base64.hpp"
#include "text/encoding.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace ag4 {
namespace {

uint32_t le32(std::span<const std::byte> b, size_t at) {
    return static_cast<uint32_t>(b[at]) | (static_cast<uint32_t>(b[at + 1]) << 8) | (static_cast<uint32_t>(b[at + 2]) << 16) |
           (static_cast<uint32_t>(b[at + 3]) << 24);
}

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool equal_nocase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (lower(a[i]) != lower(b[i])) return false;
    return true;
}

constexpr const char* kPath = "VORBIS_COMMENT";

// UTF-8 as the specification says; a text that is not valid UTF-8 is decoded as a whole with the fallback (Decision 2a of 2026-10-11).  `what`
// names the text in the warning.
std::string decode_value(std::span<const std::byte> bytes, TextFallback fallback, Budget& budget, const std::string& what,
                         const std::function<void(std::string)>& warn) {
    DecodedText d = decode_utf8_or_fallback_charged(bytes, fallback, budget);
    if (!d.replaced) return std::move(d.utf8);
    if (fallback == TextFallback::Utf8Strict) warn(what + " is not valid UTF-8: invalid bytes are replaced by U+FFFD");
    else warn(what + " is not valid UTF-8: it is read as " + text_fallback_name(fallback) + " (the text fallback)");
    return std::move(d.utf8);
}

}  // namespace

VorbisCommentRead read_vorbis_comment(std::span<const std::byte> bytes, uint64_t offset, TextFallback fallback, const Limits& limits,
                                      Budget& budget, Diagnostics& diagnostics) {
    VorbisCommentRead result;
    TagInstance& t = result.tag;
    t.type = TagType::VorbisComment;
    t.position = TagPosition::Inside;
    t.range = {offset, bytes.size()};
    const auto warn = [&](size_t at, const std::string& path, std::string text) {
        diagnostics.add(Severity::Warning, offset + at, path, std::move(text));
    };
    const auto damaged = [&](size_t at, std::string text) {
        t.damaged = true;
        warn(at, kPath, std::move(text));
    };

    if (bytes.size() < 4) {
        damaged(0, "the Vorbis comment is too short for the length of its vendor string");
        return result;
    }
    const uint32_t vendor_length = le32(bytes, 0);
    if (vendor_length > bytes.size() - 4) {
        damaged(0, "the vendor string runs past the end of the Vorbis comment");
        return result;
    }
    {
        Item v;   // the vendor string: the first item, with an empty key
        v.kind = ItemKind::Text;
        v.raw = {offset, 4 + uint64_t{vendor_length}};
        v.encoding = Encoding::Utf8;
        v.texts.push_back(decode_value(bytes.subspan(4, vendor_length), fallback, budget, "the vendor string",
                                       [&](std::string text) { warn(0, std::string(kPath) + "/vendor", std::move(text)); }));
        t.items.push_back(std::move(v));
    }
    size_t p = 4 + static_cast<size_t>(vendor_length);
    if (bytes.size() - p < 4) {
        damaged(p, "the Vorbis comment ends before the number of fields");
        return result;
    }
    const uint32_t count = le32(bytes, p);
    p += 4;
    // The count is not trusted (M2.6g Task 7, owner's decision D4): a count beyond the fields the bytes hold is damage (the fields that are there are
    // read, a warning below), not a limit; the limit applies to the fields that are there.  Nothing is allocated from the count.

    struct Value {
        size_t item;     // the index in t.items
        size_t begin;    // the value in `bytes`
        size_t length;
    };
    std::vector<Value> block_pictures, cover_art, cover_art_mime;   // deviation 4: handled behind the walk (COVERARTMIME may follow COVERART)

    for (uint32_t n = 0; n < count; ++n) {
        if (bytes.size() - p < 4) {
            damaged(p, "the Vorbis comment holds fewer fields than its count says");
            break;
        }
        const uint32_t length = le32(bytes, p);
        if (length > bytes.size() - p - 4) {
            damaged(p, "a field runs past the end of the Vorbis comment");
            break;
        }
        require_within(uint64_t{n} + 1, limits.max_items_per_tag, "the number of fields of the Vorbis comment");
        const std::span<const std::byte> field = bytes.subspan(p + 4, length);
        size_t eq = 0;
        while (eq < field.size() && field[eq] != std::byte{'='}) ++eq;

        Item i;
        i.raw = {offset + p, 4 + uint64_t{length}};
        i.encoding = Encoding::Utf8;
        if (eq == field.size() || eq == 0) {
            // no "=", or an empty name (which would be taken for the vendor string): kept as it is
            i.kind = ItemKind::Opaque;
            i.key = decode_text_charged(field, Encoding::Utf8, TextFallback::Latin1, budget).utf8;
            warn(p, kPath, eq == 0 && !field.empty() ? "a field has an empty name" : "a field has no \"=\"");
        } else {
            i.kind = ItemKind::Text;
            const std::span<const std::byte> name = field.first(eq);
            i.key = decode_text_charged(name, Encoding::Utf8, TextFallback::Latin1, budget).utf8;
            for (const std::byte c : name) {
                if (static_cast<unsigned>(c) < 0x20 || static_cast<unsigned>(c) > 0x7E) {
                    warn(p, std::string(kPath) + "/" + i.key, "the field name is outside the printable ASCII range 0x20-0x7E");
                    break;
                }
            }
            i.texts.push_back(decode_value(field.subspan(eq + 1), fallback, budget, "the value",
                                           [&](std::string text) { warn(p, std::string(kPath) + "/" + i.key, std::move(text)); }));
            const Value value{t.items.size(), p + 4 + eq + 1, length - eq - 1};
            if (equal_nocase(i.key, "METADATA_BLOCK_PICTURE")) block_pictures.push_back(value);
            else if (equal_nocase(i.key, "COVERART")) cover_art.push_back(value);
            else if (equal_nocase(i.key, "COVERARTMIME")) cover_art_mime.push_back(value);
        }
        t.items.push_back(std::move(i));
        p += 4 + static_cast<size_t>(length);
    }
    if (!t.damaged && p < bytes.size())
        diagnostics.add(Severity::Info, offset + p, kPath, std::to_string(bytes.size() - p) + " bytes behind the last field of the Vorbis comment");

    // Deviation 4 (owner, 2026-10-11): the pictures of the base64 fields, in the order of the fields
    const auto make_picture = [&](const Value& v, const std::string& what, size_t rank) {
        Item& item = t.items[v.item];
        const std::span<const std::byte> text = bytes.subspan(v.begin, v.length);
        const std::string path = std::string(kPath) + "/" + item.key;
        const uint64_t at = item.raw.offset;
        const std::optional<uint64_t> size = base64_decoded_size(text);
        if (!size || *size == 0) {
            const char* why = size ? "the value is empty" : "the value is not base64 (RFC 4648 section 4: its alphabet, padding, no line breaks)";
            diagnostics.add(Severity::Warning, at, path, std::string(why) + ": the field stays text, no picture");
            return;
        }
        const ByteRange payload{offset + v.begin, v.length};
        PictureInfo pic;
        if (what == "METADATA_BLOCK_PICTURE") {
            // the decoded block (3/4 of the text) is held before it is allocated, for as long as the picture codec reads it
            const MemoryHold block_hold(budget.memory, *size);
            const std::optional<std::vector<std::byte>> block = base64_decode(text);
            FlacPictureRead r;
            try {
                r = read_flac_picture(*block, 0, limits, budget);
            } catch (const Failure& e) {
                if (e.status() != AG4_INVALID_STRUCTURE) throw;
                diagnostics.add(Severity::Warning, at, path,
                                std::string("the decoded PICTURE block cannot be read: ") + e.what() + ": the field stays text, no picture");
                return;
            }
            for (Diagnostic& d : r.diagnostics) diagnostics.add(d.severity, at, path, std::move(d.text));
            item.mime = std::move(r.item.mime);   // moved: the strings of the picture codec are charged once
            item.description = std::move(r.item.description);
            item.numbers = r.item.numbers;
            item.value_offset = r.item.payload ? r.item.payload->offset : 0;
            item.value_size = r.item.value_size;
            item.texts = std::move(r.item.texts);   // the URI of a linked picture, else empty
            pic = std::move(r.info);
            if (!pic.linked) {
                pic.data = payload;
                pic.transform = kTransformBase64;
                pic.value_offset = item.value_offset;
                pic.size = item.value_size;
            }
        } else {
            if (rank < cover_art_mime.size()) {
                const std::string& mime = t.items[cover_art_mime[rank].item].texts.front();
                budget.memory.add(mime.size());   // the copy
                item.mime = mime;
            }
            item.value_offset = 0;
            item.value_size = *size;
            item.texts.clear();
            pic.type = PictureType::Other;   // Xiph wiki: "In the absence of other information the picture type 'Other' should be used"
            budget.memory.add(item.mime.size());   // the copy
            pic.mime = item.mime;
            pic.data = payload;
            pic.transform = kTransformBase64;
            pic.size = *size;
        }
        item.kind = ItemKind::Picture;
        item.payload = payload;
        item.transform = kTransformBase64;
        pic.item_index = v.item;
        result.pictures.push_back(std::move(pic));
        diagnostics.add(Severity::Info, at, path,
                        "a picture as base64 in the field " + what + (what == "COVERART" ? " (an old, unofficial form)" : "") +
                            ": RFC 9639 keeps pictures in PICTURE blocks");
    };
    // in field order, so that the pictures are in file order
    size_t a = 0, b = 0;
    while (a < block_pictures.size() || b < cover_art.size()) {
        const bool take_block = b == cover_art.size() || (a < block_pictures.size() && block_pictures[a].item < cover_art[b].item);
        if (take_block) {
            make_picture(block_pictures[a], "METADATA_BLOCK_PICTURE", a);
            ++a;
        } else {
            make_picture(cover_art[b], "COVERART", b);
            ++b;
        }
    }
    return result;
}

std::optional<uint32_t> vorbis_channel_mask(const TagInstance& tag) {
    for (const Item& i : tag.items) {
        if (i.kind != ItemKind::Text || i.texts.empty() || !equal_nocase(i.key, "WAVEFORMATEXTENSIBLE_CHANNEL_MASK")) continue;
        const std::string& s = i.texts.front();
        if (s.size() < 3 || s.size() > 10 || s[0] != '0' || (s[1] != 'x' && s[1] != 'X')) continue;
        uint32_t value = 0;
        bool ok = true;
        for (size_t k = 2; k < s.size() && ok; ++k) {
            const char c = s[k];
            unsigned digit;
            if (c >= '0' && c <= '9') digit = static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') digit = static_cast<unsigned>(c - 'a') + 10;
            else if (c >= 'A' && c <= 'F') digit = static_cast<unsigned>(c - 'A') + 10;
            else { ok = false; break; }
            value = (value << 4) | digit;
        }
        if (ok) return value;
    }
    return std::nullopt;
}

}  // namespace ag4
