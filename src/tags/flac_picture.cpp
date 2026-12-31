// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/flac_picture.hpp"

#include "abi/guard.hpp"
#include "text/encoding.hpp"

#include <string>
#include <utility>

namespace ag4 {
namespace {

constexpr uint64_t kMaxBlockPayload = 0xFFFFFF;   // the 24 bit length of a metadata block header

uint32_t be32(std::span<const std::byte> b, size_t at) {
    return (static_cast<uint32_t>(b[at]) << 24) | (static_cast<uint32_t>(b[at + 1]) << 16) | (static_cast<uint32_t>(b[at + 2]) << 8) |
           static_cast<uint32_t>(b[at + 3]);
}

// `n` more bytes at `p` must fit into the block (64-bit arithmetic, no overflow).
void need(std::span<const std::byte> b, uint64_t p, uint64_t n, const char* what) {
    if (p > b.size() || n > b.size() - p)
        throw Failure(AG4_INVALID_STRUCTURE, std::string("the ") + what + " of the FLAC picture runs past the end of the block");
}

}  // namespace

FlacPictureRead read_flac_picture(std::span<const std::byte> bytes, uint64_t offset, const Limits& /*limits*/, Budget& budget) {
    FlacPictureRead r;
    uint64_t p = 0;
    need(bytes, p, 8, "picture type and media type length");
    const uint32_t type = be32(bytes, 0);
    const uint32_t mime_length = be32(bytes, 4);
    p = 8;
    need(bytes, p, mime_length, "media type");
    const std::span<const std::byte> mime = bytes.subspan(static_cast<size_t>(p), mime_length);
    p += mime_length;
    need(bytes, p, 4, "description length");
    const uint32_t description_length = be32(bytes, static_cast<size_t>(p));
    p += 4;
    need(bytes, p, description_length, "description");
    const std::span<const std::byte> description = bytes.subspan(static_cast<size_t>(p), description_length);
    p += description_length;
    need(bytes, p, 20, "width, height, depth, colours and data length");
    const uint32_t width = be32(bytes, static_cast<size_t>(p));
    const uint32_t height = be32(bytes, static_cast<size_t>(p) + 4);
    const uint32_t depth = be32(bytes, static_cast<size_t>(p) + 8);
    const uint32_t colors = be32(bytes, static_cast<size_t>(p) + 12);
    const uint32_t data_length = be32(bytes, static_cast<size_t>(p) + 16);
    p += 20;
    need(bytes, p, data_length, "picture data");

    const auto warn = [&](std::string text) { r.diagnostics.push_back({Severity::Warning, offset, "PICTURE", std::move(text)}); };

    std::string media;
    bool printable = true;
    budget.memory.add(mime.size());   // the media type, before it is made
    for (const std::byte c : mime) {
        media.push_back(static_cast<char>(c));
        if (static_cast<unsigned>(c) < 0x20 || static_cast<unsigned>(c) > 0x7E) printable = false;
    }
    if (!printable) {
        warn("the media type of the picture has bytes outside the printable ASCII range 0x20-0x7E");
        media = decode_text_charged(mime, Encoding::Latin1, TextFallback::Latin1, budget).utf8;   // valid UTF-8 for the API; the raw bytes stay in the file
    }
    DecodedText desc = decode_text_charged(description, Encoding::Utf8, TextFallback::Latin1, budget);
    if (desc.replaced) warn("the description of the picture is not valid UTF-8: invalid bytes are replaced by U+FFFD");
    const bool linked = media == "-->";
    if (type > static_cast<uint32_t>(PictureType::PublisherLogo))
        warn("the picture type " + std::to_string(type) + " is reserved (RFC 9639 table 13): read as Other");

    const ByteRange data{offset + p, data_length};
    Item& item = r.item;
    budget.memory.add(7);   // the key
    item.key = "PICTURE";
    item.kind = ItemKind::Picture;
    item.raw = {offset, bytes.size()};
    budget.memory.add(media.size() + desc.utf8.size());   // the copies of the PictureInfo below take the originals
    item.mime = media;
    item.description = desc.utf8;
    item.numbers = {type, width, height, depth, colors};
    item.payload = data;
    item.value_size = data_length;
    item.encoding = Encoding::Utf8;
    if (linked)   // the URI (push_back: an initializer list would copy it)
        item.texts.push_back(decode_text_charged(bytes.subspan(static_cast<size_t>(p), data_length), Encoding::Utf8, TextFallback::Latin1, budget).utf8);

    PictureInfo& pic = r.info;
    pic.type = type <= static_cast<uint32_t>(PictureType::PublisherLogo) ? static_cast<PictureType>(type) : PictureType::Other;
    pic.mime = std::move(media);
    pic.description = std::move(desc.utf8);
    pic.linked = linked;
    if (!linked) {
        pic.data = data;
        pic.size = data_length;
    }
    return r;
}

std::vector<std::byte> build_flac_picture(const PictureSpec& spec, std::string_view description, std::span<const std::byte> data, bool in_block) {
    if (static_cast<unsigned>(spec.type) > 20) throw Failure(AG4_INTERNAL, "a PICTURE block with a picture type above 20");
    if (data.empty()) throw Failure(AG4_INTERNAL, "a PICTURE block without an image");   // the call refuses it (P6)
    // RFC 9639 8.8: the type, the length and the media type, the length and the description, width, height, depth, the colour count (0: not indexed or not known), the length and the data
    const uint64_t size = uint64_t{4} + 4 + spec.mime.size() + 4 + description.size() + 20 + data.size();
    if (size > (in_block ? uint64_t{kMaxBlockPayload} : uint64_t{0xFFFFFFFF})) throw Failure(AG4_VALUE_TOO_LARGE, in_block ? "a PICTURE block holds at most 16777215 bytes in all: the picture and its description do not fit" : "the picture is too large for its field");
    std::vector<std::byte> out;
    out.reserve(static_cast<size_t>(size));
    const auto put32 = [&](uint32_t v) {
        for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<std::byte>((v >> shift) & 0xFF));
    };
    const auto put_text = [&](std::string_view s) {
        for (const char c : s) out.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    };
    put32(static_cast<uint32_t>(spec.type));
    put32(static_cast<uint32_t>(spec.mime.size()));
    put_text(spec.mime);
    put32(static_cast<uint32_t>(description.size()));
    put_text(description);
    put32(spec.width);
    put32(spec.height);
    put32(spec.depth);
    put32(spec.colors);
    put32(static_cast<uint32_t>(data.size()));
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

}  // namespace ag4
