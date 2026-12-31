// SPDX-License-Identifier: LGPL-2.1-or-later
// The specifications: JPEG (ITU-T T.81, B.2: markers and the frame header), PNG (ISO/IEC 15948, 11.2.2 IHDR), GIF89a (logical screen
// descriptor), BMP (BITMAPINFOHEADER and BITMAPCOREHEADER), TIFF 6.0 (image file directory: ImageWidth 256, ImageLength 257,
// BitsPerSample 258, SamplesPerPixel 277), WebP container (RFC 9649: VP8, VP8L, VP8X), HEIF (ISO/IEC 23008-12: ftyp brands, meta/iprp/ipco
// with ispe and pixi) and AVIF (an HEIF brand).
#include "images/image_info.hpp"

#include <array>
#include <cstring>
#include <optional>
#include <string_view>

namespace ag4 {
namespace {

class Reader {
public:
    explicit Reader(std::span<const std::byte> b) : b_(b) {}
    size_t size() const noexcept { return b_.size(); }
    bool has(uint64_t at, uint64_t n) const noexcept { return at <= b_.size() && n <= b_.size() - at; }
    unsigned u8(uint64_t at) const noexcept { return static_cast<unsigned>(b_[static_cast<size_t>(at)]); }
    uint32_t be16(uint64_t at) const noexcept { return (u8(at) << 8) | u8(at + 1); }
    uint32_t le16(uint64_t at) const noexcept { return u8(at) | (u8(at + 1) << 8); }
    uint32_t be32(uint64_t at) const noexcept { return (be16(at) << 16) | be16(at + 2); }
    uint32_t le32(uint64_t at) const noexcept { return le16(at) | (le16(at + 2) << 16); }
    uint32_t le24(uint64_t at) const noexcept { return u8(at) | (u8(at + 1) << 8) | (u8(at + 2) << 16); }
    bool is(uint64_t at, std::string_view s) const noexcept { return has(at, s.size()) && std::memcmp(b_.data() + at, s.data(), s.size()) == 0; }

private:
    std::span<const std::byte> b_;
};

bool is_sof(unsigned m) { return m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC; }

ImageInfo jpeg(const Reader& r) {
    ImageInfo info;
    info.format = ImageFormat::Jpeg;
    uint64_t p = 2;
    for (;;) {
        if (!r.has(p, 2)) {
            info.needed = p + 2;
            return info;
        }
        if (r.u8(p) != 0xFF) return info;   // not a marker: damaged
        const unsigned m = r.u8(p + 1);
        if (m == 0xFF) {   // fill byte
            ++p;
            continue;
        }
        if (m == 0x01 || (m >= 0xD0 && m <= 0xD7)) {   // stand-alone markers
            p += 2;
            continue;
        }
        if (m == 0xD9 || m == 0xDA) return info;   // end of image, start of scan: no frame header in front of it
        if (!r.has(p + 2, 2)) {
            info.needed = p + 4;
            return info;
        }
        const uint32_t length = r.be16(p + 2);
        if (length < 2) return info;
        if (is_sof(m)) {
            if (!r.has(p + 4, 6)) {
                info.needed = p + 10;
                return info;
            }
            info.depth = r.u8(p + 4) * r.u8(p + 9);
            info.height = r.be16(p + 5);
            info.width = r.be16(p + 7);
            return info;
        }
        p += 2 + length;
    }
}

ImageInfo png(const Reader& r) {
    ImageInfo info;
    info.format = ImageFormat::Png;
    if (!r.has(8, 25)) {
        info.needed = 33;
        return info;
    }
    if (!r.is(12, "IHDR")) return info;
    info.width = r.be32(16);
    info.height = r.be32(20);
    const unsigned bits = r.u8(24);
    const unsigned colour = r.u8(25);
    static constexpr std::array<unsigned, 7> kChannels = {1, 0, 3, 1, 2, 0, 4};   // grey, -, RGB, palette, grey+alpha, -, RGBA
    if (colour < kChannels.size()) info.depth = bits * kChannels[colour];
    return info;
}

ImageInfo gif(const Reader& r) {
    ImageInfo info;
    info.format = ImageFormat::Gif;
    if (!r.has(6, 5)) {
        info.needed = 11;
        return info;
    }
    info.width = r.le16(6);
    info.height = r.le16(8);
    const unsigned packed = r.u8(10);
    if (packed & 0x80) info.depth = (packed & 0x07) + 1;   // the size of the global colour table
    return info;
}

ImageInfo bmp(const Reader& r) {
    ImageInfo info;
    info.format = ImageFormat::Bmp;
    if (!r.has(14, 4)) {
        info.needed = 18;
        return info;
    }
    const uint32_t header = r.le32(14);
    if (header == 12) {   // BITMAPCOREHEADER: 16-bit sizes
        if (!r.has(18, 8)) {
            info.needed = 26;
            return info;
        }
        info.width = r.le16(18);
        info.height = r.le16(20);
        info.depth = r.le16(24);
        return info;
    }
    if (header < 40) return info;
    if (!r.has(18, 12)) {
        info.needed = 30;
        return info;
    }
    const auto w = static_cast<int32_t>(r.le32(18));
    const auto h = static_cast<int32_t>(r.le32(22));
    info.width = w < 0 ? 0 : static_cast<uint32_t>(w);
    info.height = h < 0 ? static_cast<uint32_t>(-static_cast<int64_t>(h)) : static_cast<uint32_t>(h);   // negative: rows top-down
    info.depth = r.le16(28);
    return info;
}

ImageInfo tiff(const Reader& r) {
    ImageInfo info;
    info.format = ImageFormat::Tiff;
    const bool le = r.u8(0) == 'I';
    auto u16 = [&](uint64_t at) { return le ? r.le16(at) : r.be16(at); };
    auto u32 = [&](uint64_t at) { return le ? r.le32(at) : r.be32(at); };
    if (!r.has(4, 4)) {
        info.needed = 8;
        return info;
    }
    const uint64_t ifd = u32(4);
    if (!r.has(ifd, 2)) {
        info.needed = ifd + 2;
        return info;
    }
    const uint32_t count = u16(ifd);
    if (!r.has(ifd + 2, uint64_t{count} * 12)) {
        info.needed = ifd + 2 + uint64_t{count} * 12;
        return info;
    }
    uint32_t bits = 0, samples = 1;
    for (uint32_t i = 0; i < count; ++i) {
        const uint64_t e = ifd + 2 + uint64_t{i} * 12;
        const uint32_t tag = u16(e);
        const uint32_t type = u16(e + 2);
        const uint32_t n = u32(e + 4);
        const uint32_t value = type == 3 ? u16(e + 8) : u32(e + 8);   // SHORT or LONG, the first value in the entry
        if (tag == 256) info.width = value;
        else if (tag == 257) info.height = value;
        else if (tag == 277) samples = value;
        else if (tag == 258) {
            if (n == 1 || (type == 3 && n == 2)) bits = value;   // the first one; with more the values lie elsewhere
            else if (type == 3) {
                const uint64_t at = u32(e + 8);
                if (r.has(at, 2)) bits = u16(at);
                else info.needed = at + 2;
            }
        }
    }
    if (bits && !info.needed) info.depth = bits * samples;
    return info;
}

ImageInfo webp(const Reader& r) {
    ImageInfo info;
    info.format = ImageFormat::WebP;
    if (!r.has(12, 8)) {
        info.needed = 20;
        return info;
    }
    if (r.is(12, "VP8 ")) {   // lossy: frame tag (3), start code 9D 01 2A, 14-bit width and height
        if (!r.has(20, 10)) {
            info.needed = 30;
            return info;
        }
        if (r.u8(23) != 0x9D || r.u8(24) != 0x01 || r.u8(25) != 0x2A) return info;
        info.width = r.le16(26) & 0x3FFF;
        info.height = r.le16(28) & 0x3FFF;
        info.depth = 24;
    } else if (r.is(12, "VP8L")) {   // lossless: signature 2F, 14 bits width - 1, 14 bits height - 1, alpha_is_used
        if (!r.has(20, 5)) {
            info.needed = 25;
            return info;
        }
        if (r.u8(20) != 0x2F) return info;
        const uint32_t bits = r.le32(21);
        info.width = (bits & 0x3FFF) + 1;
        info.height = ((bits >> 14) & 0x3FFF) + 1;
        info.depth = (bits >> 28) & 1 ? 32 : 24;
    } else if (r.is(12, "VP8X")) {   // extended: flags (alpha 0x10), canvas width - 1 and height - 1 in 24 bits
        if (!r.has(20, 10)) {
            info.needed = 30;
            return info;
        }
        info.width = r.le24(24) + 1;
        info.height = r.le24(27) + 1;
        info.depth = r.u8(20) & 0x10 ? 32 : 24;
    }
    return info;
}

// ISOBMFF boxes: size (32 bits, 1 = 64 bits follow, 0 = to the end), type.
struct Box {
    uint64_t start = 0, body = 0, end = 0;
    std::string_view type;
};

std::optional<Box> box_at(const Reader& r, uint64_t p, uint64_t limit, std::span<const std::byte> bytes) {
    if (!r.has(p, 8) || p + 8 > limit) return std::nullopt;
    uint64_t size = r.be32(p);
    uint64_t body = p + 8;
    if (size == 1) {
        if (!r.has(p + 8, 8)) return std::nullopt;
        size = (uint64_t{r.be32(p + 8)} << 32) | r.be32(p + 12);
        body = p + 16;
    } else if (size == 0) {
        size = limit - p;
    }
    if (size < body - p || size > limit - p) return std::nullopt;
    return Box{p, body, p + size, std::string_view(reinterpret_cast<const char*>(bytes.data() + p + 4), 4)};
}

std::optional<Box> child(const Reader& r, const Box& parent, uint64_t first, std::string_view type, std::span<const std::byte> bytes) {
    for (uint64_t p = first; p < parent.end;) {
        const std::optional<Box> b = box_at(r, p, parent.end, bytes);
        if (!b) return std::nullopt;
        if (b->type == type) return b;
        p = b->end;
    }
    return std::nullopt;
}

ImageInfo heif(const Reader& r, std::span<const std::byte> bytes, ImageFormat format, bool hevc) {
    ImageInfo info;
    info.format = format;
    info.hevc = hevc;
    const Box file{0, 0, r.size(), {}};
    const std::optional<Box> ftyp = box_at(r, 0, r.size(), bytes);
    if (!ftyp) return info;
    const std::optional<Box> meta = child(r, file, ftyp->end, "meta", bytes);
    if (!meta) {
        info.needed = 0;
        return info;
    }
    const std::optional<Box> iprp = child(r, *meta, meta->body + 4, "iprp", bytes);   // meta is a FullBox
    if (!iprp) return info;
    const std::optional<Box> ipco = child(r, *iprp, iprp->body, "ipco", bytes);
    if (!ipco) return info;
    if (const auto ispe = child(r, *ipco, ipco->body, "ispe", bytes); ispe && r.has(ispe->body + 4, 8)) {
        info.width = r.be32(ispe->body + 4);
        info.height = r.be32(ispe->body + 8);
    }
    if (const auto pixi = child(r, *ipco, ipco->body, "pixi", bytes); pixi && r.has(pixi->body + 4, 1)) {
        const unsigned channels = r.u8(pixi->body + 4);
        if (r.has(pixi->body + 5, channels))
            for (unsigned c = 0; c < channels; ++c) info.depth += r.u8(pixi->body + 5 + c);
    }
    return info;
}

// AVIF or HEIF from the brands of ftyp (major brand and compatible brands), or nothing.
struct HeifFamily {
    ImageFormat format = ImageFormat::Unknown;
    bool hevc = false;
};

std::optional<HeifFamily> heif_family(const Reader& r) {
    if (!r.is(4, "ftyp") || !r.has(0, 12)) return std::nullopt;
    const uint64_t size = r.be32(0);
    bool heif = false, hevc = false;
    for (uint64_t p = 8; p + 4 <= size && r.has(p, 4); p += 4) {
        if (p == 12) continue;   // the minor version
        if (r.is(p, "avif") || r.is(p, "avis")) return HeifFamily{ImageFormat::Avif, false};
        if (r.is(p, "heic") || r.is(p, "heix") || r.is(p, "heim") || r.is(p, "heis")) hevc = heif = true;
        if (r.is(p, "mif1")) heif = true;
    }
    if (heif) return HeifFamily{ImageFormat::Heif, hevc};
    return std::nullopt;
}

}  // namespace

ImageInfo image_info(std::span<const std::byte> head) {
    const Reader r(head);
    if (r.has(0, 3) && r.u8(0) == 0xFF && r.u8(1) == 0xD8 && r.u8(2) == 0xFF) return jpeg(r);
    if (r.is(0, "\x89PNG\r\n\x1a\n")) return png(r);
    if (r.is(0, "GIF87a") || r.is(0, "GIF89a")) return gif(r);
    if (r.is(0, "BM")) return bmp(r);
    if (r.is(0, "II*") || r.is(0, std::string_view("MM\0*", 4))) return tiff(r);
    if (r.is(0, "RIFF") && r.is(8, "WEBP")) return webp(r);
    if (const auto f = heif_family(r)) return heif(r, head, f->format, f->hevc);
    return ImageInfo{};
}

std::string_view image_mime(ImageFormat format, bool hevc) {
    switch (format) {
        case ImageFormat::Jpeg: return "image/jpeg";
        case ImageFormat::Png: return "image/png";
        case ImageFormat::Gif: return "image/gif";
        case ImageFormat::Bmp: return "image/bmp";
        case ImageFormat::Tiff: return "image/tiff";
        case ImageFormat::WebP: return "image/webp";
        case ImageFormat::Avif: return "image/avif";
        case ImageFormat::Heif: return hevc ? "image/heic" : "image/heif";
        case ImageFormat::Unknown:
        case ImageFormat::Link: break;
    }
    return {};
}

std::string_view image_extension(ImageFormat format, bool hevc) {
    switch (format) {
        case ImageFormat::Jpeg: return "jpg";
        case ImageFormat::Png: return "png";
        case ImageFormat::Gif: return "gif";
        case ImageFormat::Bmp: return "bmp";
        case ImageFormat::Tiff: return "tif";
        case ImageFormat::WebP: return "webp";
        case ImageFormat::Avif: return "avif";
        case ImageFormat::Heif: return hevc ? "heic" : "heif";
        case ImageFormat::Unknown:
        case ImageFormat::Link: break;
    }
    return {};
}

}  // namespace ag4
